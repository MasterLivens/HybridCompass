import os, re, uuid, math, subprocess

SYM_DIR = r'D:\Program Files\KiCad\10.0\share\kicad\symbols'
HW_DIR = r'd:\Work\LowPriceCompass\hardware'
CUSTOM_SYM = os.path.join(HW_DIR, 'LowPriceCompass_Lib.kicad_sym')
SCH_PATH = os.path.join(HW_DIR, 'LowPriceCompass.kicad_sch')
ROOT_UUID = "a3662c8b-c768-47d2-a036-63852100fe9b"

def new_uuid():
    return str(uuid.uuid4())

def fmt(v):
    v = round(v, 4)
    if abs(v - round(v)) < 1e-6:
        return str(int(round(v)))
    return f"{v:.4f}".rstrip('0').rstrip('.')

# --- Parse S-expressions to extract exact pin coords AND flatten extends ---
def tokenize_sexp(s):
    tokens = []
    i, n = 0, len(s)
    while i < n:
        c = s[i]
        if c.isspace():
            i += 1
        elif c in '()':
            tokens.append(c); i += 1
        elif c == '"':
            j = i + 1
            while j < n and s[j] != '"':
                if s[j] == '\\': j += 2
                else: j += 1
            tokens.append(s[i:j+1]); i = j + 1
        else:
            j = i
            while j < n and not s[j].isspace() and s[j] not in '()"':
                j += 1
            tokens.append(s[i:j]); i = j
    return tokens

def parse_sexp(s):
    stack = [[]]
    for t in tokenize_sexp(s):
        if t == '(':
            lst = []
            stack[-1].append(lst)
            stack.append(lst)
        elif t == ')':
            stack.pop()
        else:
            stack[-1].append(t)
    return stack[0][0]

def serialize_sexp(node, indent=2):
    if not isinstance(node, list):
        return str(node)
    if not node:
        return "()"
    head = node[0]
    # Compact leaf lists
    if all(not isinstance(x, list) for x in node) and len(node) <= 6:
        return "(" + " ".join(str(x) for x in node) + ")"
    pad = " " * indent
    parts = [f"({head}"]
    for item in node[1:]:
        if isinstance(item, list):
            parts.append("\n" + pad + "  " + serialize_sexp(item, indent + 2))
        else:
            parts[0] += f" {item}"
    parts.append("\n" + pad + ")")
    return "".join(parts)

LIB_CACHE = {}

def load_lib(lib_name):
    if lib_name in LIB_CACHE:
        return LIB_CACHE[lib_name]
    path = CUSTOM_SYM if lib_name == 'LowPriceCompass_Lib' else os.path.join(SYM_DIR, f'{lib_name}.kicad_sym')
    tree = parse_sexp(open(path, encoding='utf-8').read())
    syms = {}
    for item in tree[1:]:
        if isinstance(item, list) and item and item[0] == 'symbol':
            sname = item[1].strip('"')
            syms[sname] = item
    LIB_CACHE[lib_name] = syms
    return syms

def get_flattened_lib_symbol(lib_id):
    lib_name, sym_name = lib_id.split(':', 1)
    syms = load_lib(lib_name)
    import copy
    node = copy.deepcopy(syms[sym_name])
    ext = [x[1].strip('"') for x in node if isinstance(x, list) and x and x[0] == 'extends']
    if ext:
        parent_name = ext[0]
        parent = copy.deepcopy(syms[parent_name])
        # Build merged symbol: start from parent, override properties from child, rename sub-symbols
        child_props = {x[1].strip('"'): x for x in node if isinstance(x, list) and x and x[0] == 'property'}
        merged = ['symbol', f'"{lib_id}"']
        for item in parent[2:]:
            if isinstance(item, list) and item:
                if item[0] == 'property':
                    pname = item[1].strip('"')
                    merged.append(child_props.pop(pname, item))
                elif item[0] == 'symbol':
                    sub_name = item[1].strip('"')
                    new_sub = copy.deepcopy(item)
                    new_sub[1] = f'"{sub_name.replace(parent_name, sym_name, 1)}"'
                    merged.append(new_sub)
                else:
                    merged.append(item)
        for k, v in child_props.items():
            merged.append(v)
        node = merged
    else:
        node[1] = f'"{lib_id}"'
    return node

def extract_symbol_pins(lib_node):
    """Returns dict pin_num -> (sx, sy, sangle, pin_name, pin_type)"""
    pins = {}
    for sub in lib_node:
        if isinstance(sub, list) and sub and sub[0] == 'symbol':
            for p in sub:
                if isinstance(p, list) and p and p[0] == 'pin':
                    ptype = p[1]
                    at = [x for x in p if isinstance(x, list) and x[0] == 'at'][0]
                    nm = [x[1].strip('"') for x in p if isinstance(x, list) and x[0] == 'name'][0]
                    nb = [x[1].strip('"') for x in p if isinstance(x, list) and x[0] == 'number'][0]
                    pins[nb] = (float(at[1]), float(at[2]), float(at[3]), nm, ptype)
    return pins

class SchematicBuilder:
    def __init__(self):
        self.lib_symbols = {}
        self.pins_db = {}
        self.instances = []
        self.wires = []
        self.labels = []
        self.no_connects = []
        self.junctions = []
        self.graphics = []
        self.pwr_idx = 1

    def ensure_lib(self, lib_id):
        if lib_id not in self.lib_symbols:
            node = get_flattened_lib_symbol(lib_id)
            self.lib_symbols[lib_id] = node
            self.pins_db[lib_id] = extract_symbol_pins(node)

    def add_comp(self, ref, lib_id, value, footprint, cx, cy, rot=0, dnp=False, lcsc="", extra_props=None):
        self.ensure_lib(lib_id)
        inst_uuid = new_uuid()
        in_bom = "no" if ref.startswith("#") else "yes"
        on_board = "no" if ref.startswith("#") else "yes"
        dnp_str = "yes" if dnp else "no"
        # Place Ref and Value neatly above/below or beside
        ref_hide = " (hide yes)" if ref.startswith("#") else ""
        props = [
            f'    (property "Reference" "{ref}" (at {fmt(cx)} {fmt(cy - 5.08)} 0) (effects (font (size 1.27 1.27)){ref_hide}))',
            f'    (property "Value" "{value}" (at {fmt(cx)} {fmt(cy + 5.08)} 0) (effects (font (size 1.27 1.27))))',
            f'    (property "Footprint" "{footprint}" (at {fmt(cx)} {fmt(cy)} 0) (effects (font (size 1.27 1.27)) (hide yes)))',
            f'    (property "Datasheet" "" (at {fmt(cx)} {fmt(cy)} 0) (effects (font (size 1.27 1.27)) (hide yes)))',
        ]
        if lcsc:
            props.append(f'    (property "LCSC" "{lcsc}" (at {fmt(cx)} {fmt(cy)} 0) (effects (font (size 1.27 1.27)) (hide yes)))')
        if extra_props:
            for k, v in extra_props.items():
                props.append(f'    (property "{k}" "{v}" (at {fmt(cx)} {fmt(cy)} 0) (effects (font (size 1.27 1.27)) (hide yes)))')

        pin_uuids = "\n".join(f'    (pin "{pnum}" (uuid {new_uuid()}))' for pnum in self.pins_db[lib_id].keys())
        inst = f'''  (symbol (lib_id "{lib_id}") (at {fmt(cx)} {fmt(cy)} {rot}) (unit 1)
    (exclude_from_sim no) (in_bom {in_bom}) (on_board {on_board}) (dnp {dnp_str})
    (uuid {inst_uuid})
{chr(10).join(props)}
{pin_uuids}
    (instances
      (project "LowPriceCompass"
        (path "/{ROOT_UUID}" (reference "{ref}") (unit 1))
      )
    )
  )'''
        self.instances.append(inst)
        return {'ref': ref, 'lib_id': lib_id, 'cx': cx, 'cy': cy, 'rot': rot}

    def pin_pos(self, comp, pin_num):
        sx, sy, sangle, _, _ = self.pins_db[comp['lib_id']][str(pin_num)]
        rad = math.radians(comp['rot'])
        rx = sx * math.cos(rad) - sy * math.sin(rad)
        ry = sx * math.sin(rad) + sy * math.cos(rad)
        px = comp['cx'] + rx
        py = comp['cy'] - ry
        out_ang = (sangle + 180 + comp['rot']) % 360
        dx = round(math.cos(math.radians(out_ang)))
        dy = -round(math.sin(math.radians(out_ang)))
        return (round(px, 4), round(py, 4), dx, dy, out_ang)

    def add_wire(self, x1, y1, x2, y2):
        if abs(x1 - x2) < 1e-4 and abs(y1 - y2) < 1e-4:
            return
        self.wires.append(f'''  (wire (pts (xy {fmt(x1)} {fmt(y1)}) (xy {fmt(x2)} {fmt(y2)}))
    (stroke (width 0) (type default))
    (uuid {new_uuid()})
  )''')

    def add_label(self, net_name, x, y, angle=0):
        self.labels.append(f'''  (label "{net_name}" (at {fmt(x)} {fmt(y)} {int(angle)})
    (effects (font (size 1.27 1.27)) (justify left bottom))
    (uuid {new_uuid()})
  )''')

    def stub_net(self, comp, pin_num, net_name, stub_len=5.08):
        px, py, dx, dy, out_ang = self.pin_pos(comp, pin_num)
        ex, ey = px + dx * stub_len, py + dy * stub_len
        self.add_wire(px, py, ex, ey)
        # Choose readable label angle: 0 for right, 180 for left, 90 for up, 270 for down
        lang = { (1,0): 0, (-1,0): 180, (0,-1): 90, (0,1): 270 }.get((dx, dy), 0)
        self.add_label(net_name, ex, ey, lang)
        return (ex, ey)

    def mark_nc(self, comp, *pin_nums):
        for p in pin_nums:
            px, py, _, _, _ = self.pin_pos(comp, p)
            self.no_connects.append(f'  (no_connect (at {fmt(px)} {fmt(py)}) (uuid {new_uuid()}))')

    def connect_L(self, comp1, pin1, comp2, pin2):
        x1, y1, _, _, _ = self.pin_pos(comp1, pin1)
        x2, y2, _, _, _ = self.pin_pos(comp2, pin2)
        if abs(x1 - x2) < 1e-4 or abs(y1 - y2) < 1e-4:
            self.add_wire(x1, y1, x2, y2)
        else:
            self.add_wire(x1, y1, x2, y1)
            self.add_wire(x2, y1, x2, y2)

    def add_box(self, title, x1, y1, x2, y2):
        self.graphics.append(f'''  (rectangle (start {fmt(x1)} {fmt(y1)}) (end {fmt(x2)} {fmt(y2)})
    (stroke (width 0.254) (type dash) (color 60 100 160 1))
    (fill (type none))
    (uuid {new_uuid()})
  )
  (text "{title}" (exclude_from_sim no) (at {fmt(x1 + 2.54)} {fmt(y1 + 5.08)} 0)
    (effects (font (size 2.54 2.54) bold) (justify left bottom))
    (uuid {new_uuid()})
  )''')

    def add_pwr_flag(self, net_name, x, y):
        ref = f"#FLG{self.pwr_idx:02d}"
        self.pwr_idx += 1
        c = self.add_comp(ref, "power:PWR_FLAG", "PWR_FLAG", "", x, y, 0)
        px, py, _, _, _ = self.pin_pos(c, "1")
        self.add_wire(px, py, px + 5.08, py)
        self.add_label(net_name, px + 5.08, py, 0)

sb = SchematicBuilder()

# Standard Footprints (Hand-solder friendly + SMT mass-production ready!)
FP_R0603   = "Resistor_SMD:R_0603_1608Metric_Pad0.98x0.95mm_HandSolder"
FP_R0805   = "Resistor_SMD:R_0805_2012Metric_Pad1.20x1.40mm_HandSolder"
FP_C0603   = "Capacitor_SMD:C_0603_1608Metric_Pad1.08x0.95mm_HandSolder"
FP_C0805   = "Capacitor_SMD:C_0805_2012Metric_Pad1.18x1.45mm_HandSolder"
FP_C1206   = "Capacitor_SMD:C_1206_3216Metric_Pad1.33x1.80mm_HandSolder"
FP_CELEC   = "Capacitor_SMD:CP_Elec_6.3x5.4"
FP_LED0805 = "LED_SMD:LED_0805_2012Metric_Pad1.15x1.40mm_HandSolder"
FP_FUSE    = "Fuse:Fuse_1206_3216Metric_Pad1.42x1.75mm_HandSolder"
FP_DSMA    = "Diode_SMD:D_SMA_Handsoldering"
FP_DSMB    = "Diode_SMD:D_SMB_Handsoldering"
FP_L0603   = "Inductor_SMD:L_0603_1608Metric_Pad1.05x0.95mm_HandSolder"
FP_LPWR    = "Inductor_SMD:L_Sunlord_SWPA6045S"
FP_SOIC8   = "Package_SO:SOIC-8_3.9x4.9mm_P1.27mm"
FP_SOT223  = "Package_TO_SOT_SMD:SOT-223-3_TabPin2"
FP_SOT23_5 = "Package_TO_SOT_SMD:SOT-23-5_HandSoldering"
FP_SOT23   = "Package_TO_SOT_SMD:SOT-23"
FP_SW      = "Button_Switch_SMD:SW_SPST_PTS645Sx43SMTR92"
FP_USBC    = "Connector_USB:USB_C_Receptacle_HRO_TYPE-C-31-M-12"
FP_SMA     = "Connector_Coaxial:SMA_Samtec_SMA-J-P-H-ST-EM1_EdgeMount"
FP_UFL     = "Connector_Coaxial:U.FL_Hirose_U.FL-R-SMT-1_Vertical"
FP_TB2     = "TerminalBlock:TerminalBlock_MaiXu_MX126-5.0-02P_1x02_P5.00mm"
FP_TB5     = "TerminalBlock_4Ucon:TerminalBlock_4Ucon_1x05_P3.50mm_Horizontal"

# ==============================================================================
# SECTION 1: 9~36V Marine Input Protection, Buck 5V & Dual Clean 3.3V Rails
# ==============================================================================
sb.add_box("1. MARINE 9-36V POWER, USB OR-ING & DUAL 3.3V LDOs", 15.24, 15.24, 284.48, 134.62)

J1 = sb.add_comp("J1", "Connector:Screw_Terminal_01x02", "PWR_9-36V", FP_TB2, 35.56, 40.64, 180)
sb.stub_net(J1, 1, "VIN_RAW")
sb.stub_net(J1, 2, "GND")

F1 = sb.add_comp("F1", "Device:Polyfuse", "1A/60V", FP_FUSE, 63.50, 38.10, 90)
sb.stub_net(F1, 1, "VIN_RAW")
sb.stub_net(F1, 2, "VIN_FUSED")

D1 = sb.add_comp("D1", "Device:D_TVS", "SMBJ36CA", FP_DSMB, 88.90, 53.34, 90)
sb.stub_net(D1, 1, "VIN_FUSED")
sb.stub_net(D1, 2, "GND")

D2 = sb.add_comp("D2", "Diode:SS36", "SS36", FP_DSMA, 114.30, 38.10, 180) # rot=180: Pin 2(A) left, Pin 1(K) right
sb.stub_net(D2, 2, "VIN_FUSED")
sb.stub_net(D2, 1, "VIN_PROT")

C1 = sb.add_comp("C1", "Device:C_Polarized", "47uF/50V", FP_CELEC, 139.70, 53.34, 0)
sb.stub_net(C1, 1, "VIN_PROT"); sb.stub_net(C1, 2, "GND")
C2 = sb.add_comp("C2", "Device:C", "100nF/50V", FP_C0805, 160.02, 53.34, 0)
sb.stub_net(C2, 1, "VIN_PROT"); sb.stub_net(C2, 2, "GND")

# Battery voltage divider
R1 = sb.add_comp("R1", "Device:R", "100k", FP_R0603, 182.88, 43.18, 0)
sb.stub_net(R1, 1, "VIN_PROT"); sb.stub_net(R1, 2, "VIN_ADC")
R2 = sb.add_comp("R2", "Device:R", "10k", FP_R0603, 182.88, 63.50, 0)
sb.stub_net(R2, 1, "VIN_ADC"); sb.stub_net(R2, 2, "GND")
C3 = sb.add_comp("C3", "Device:C", "100nF", FP_C0603, 203.20, 63.50, 0)
sb.stub_net(C3, 1, "VIN_ADC"); sb.stub_net(C3, 2, "GND")

# XL1509-5.0 Buck
U6 = sb.add_comp("U6", "Regulator_Switching:XL1509-5.0", "XL1509-5.0", FP_SOIC8, 236.22, 48.26, 0)
sb.stub_net(U6, 1, "VIN_PROT")
sb.stub_net(U6, 4, "GND")
sb.stub_net(U6, 5, "GND")
# Connect stacked GND pins 6,7,8 directly at same pin coordinate (already connected by coincidence, add stub once)
sb.stub_net(U6, 2, "BUCK_SW")
sb.stub_net(U6, 3, "+5V_BUCK")

D3 = sb.add_comp("D3", "Diode:SS36", "SS36", FP_DSMA, 264.16, 63.50, 90) # rot=90: Pin 1(K) top? Wait: D2 Pin1=(-3.81,0)->rot90=(0,3.81)=cy-3.81=TOP!
sb.stub_net(D3, 1, "BUCK_SW"); sb.stub_net(D3, 2, "GND")

L1 = sb.add_comp("L1", "Device:L", "47uH/2A", FP_LPWR, 264.16, 35.56, 90)
sb.stub_net(L1, 1, "BUCK_SW"); sb.stub_net(L1, 2, "+5V_BUCK")

C4 = sb.add_comp("C4", "Device:C_Polarized", "100uF/16V", FP_CELEC, 35.56, 104.14, 0)
sb.stub_net(C4, 1, "+5V_BUCK"); sb.stub_net(C4, 2, "GND")
C5 = sb.add_comp("C5", "Device:C", "100nF", FP_C0603, 55.88, 104.14, 0)
sb.stub_net(C5, 1, "+5V_BUCK"); sb.stub_net(C5, 2, "GND")

# OR-ing Schottky diodes (+5V_BUCK and VBUS_USB -> +5V)
D4 = sb.add_comp("D4", "Diode:SS36", "SS36", FP_DSMA, 83.82, 93.98, 180)
sb.stub_net(D4, 2, "+5V_BUCK"); sb.stub_net(D4, 1, "+5V")
D5 = sb.add_comp("D5", "Diode:SS36", "SS36", FP_DSMA, 83.82, 114.30, 180)
sb.stub_net(D5, 2, "VBUS_USB"); sb.stub_net(D5, 1, "+5V")

# U7: AMS1117-3.3 (+3V3 MCU & Wi-Fi rail)
U7 = sb.add_comp("U7", "Regulator_Linear:AMS1117-3.3", "AMS1117-3.3", FP_SOT223, 134.62, 101.60, 0)
sb.stub_net(U7, 3, "+5V"); sb.stub_net(U7, 1, "GND"); sb.stub_net(U7, 2, "+3V3")
C6 = sb.add_comp("C6", "Device:C", "10uF", FP_C0805, 114.30, 114.30, 0)
sb.stub_net(C6, 1, "+5V"); sb.stub_net(C6, 2, "GND")
C7 = sb.add_comp("C7", "Device:C", "22uF", FP_C0805, 157.48, 114.30, 0)
sb.stub_net(C7, 1, "+3V3"); sb.stub_net(C7, 2, "GND")
C8 = sb.add_comp("C8", "Device:C", "100nF", FP_C0603, 175.26, 114.30, 0)
sb.stub_net(C8, 1, "+3V3"); sb.stub_net(C8, 2, "GND")

# Power LED
R3 = sb.add_comp("R3", "Device:R", "1k", FP_R0603, 193.04, 96.52, 0)
sb.stub_net(R3, 1, "+3V3"); sb.stub_net(R3, 2, "LED_PWR_A")
D6 = sb.add_comp("D6", "Device:LED", "PWR_GRN", FP_LED0805, 193.04, 116.84, 90) # rot=90: Pin 1(K) top? Wait: LED Pin1=(-3.81,0) K, Pin2=(3.81,0) A! At rot=270: Pin2(A) is TOP!
# Wait! Let's check Device:LED: Pin 1=K at (-3.81, 0), Pin 2=A at (+3.81, 0).
# With rot=270: rx = sy = 0, ry = -sx => Pin 2 (+3.81,0) -> ry=-3.81 -> py = cy - (-3.81) = cy + 3.81 (BOTTOM)!
# With rot=90: rx = -sy = 0, ry = sx => Pin 2 (+3.81,0) -> ry=+3.81 -> py = cy - 3.81 (TOP), Pin 1 (K) -> BOTTOM!
# Let's verify: at rot=90, sx=+3.81 -> ry=+3.81 -> py = cy - 3.81 (TOP = Anode!). sx=-3.81 -> py = cy + 3.81 (BOTTOM = Cathode!).
sb.stub_net(D6, 2, "LED_PWR_A"); sb.stub_net(D6, 1, "GND")

# U8: AP2112K-3.3 (+3V3_SENS ultra-clean GNSS + IMU/Mag rail)
U8 = sb.add_comp("U8", "Regulator_Linear:AP2112K-3.3", "AP2112K-3.3", FP_SOT23_5, 236.22, 101.60, 0)
sb.stub_net(U8, 1, "+5V"); sb.stub_net(U8, 3, "+5V"); sb.stub_net(U8, 2, "GND"); sb.stub_net(U8, 5, "+3V3_SENS")
sb.mark_nc(U8, 4)
C9 = sb.add_comp("C9", "Device:C", "10uF", FP_C0805, 213.36, 116.84, 0)
sb.stub_net(C9, 1, "+5V"); sb.stub_net(C9, 2, "GND")
C10 = sb.add_comp("C10", "Device:C", "22uF", FP_C0805, 256.54, 116.84, 0)
sb.stub_net(C10, 1, "+3V3_SENS"); sb.stub_net(C10, 2, "GND")
C11 = sb.add_comp("C11", "Device:C", "100nF", FP_C0603, 274.32, 116.84, 0)
sb.stub_net(C11, 1, "+3V3_SENS"); sb.stub_net(C11, 2, "GND")

# PWR_FLAGs to satisfy KiCad ERC on passive-fed rails
sb.add_pwr_flag("GND", 35.56, 71.12)
sb.add_pwr_flag("VIN_PROT", 88.90, 71.12)
sb.add_pwr_flag("+5V", 142.24, 71.12)

# ==============================================================================
# SECTION 2: ESP32-S3-WROOM-1-N16R8 + Native USB-C + Buttons + Status LEDs
# ==============================================================================
sb.add_box("2. ESP32-S3-WROOM-1-N16R8 (WI-FI + BLE 5.0) & NATIVE USB-C", 294.64, 15.24, 579.12, 185.42)

U1 = sb.add_comp("U1", "RF_Module:ESP32-S3-WROOM-1", "ESP32-S3-WROOM-1-N16R8", "RF_Module:ESP32-S3-WROOM-1", 406.40, 96.52, 0)
sb.stub_net(U1, 2, "+3V3")
sb.stub_net(U1, 1, "GND") # Pins 40, 41 share exact coordinate (0, -27.94) with Pin 1!
sb.stub_net(U1, 3, "MCU_EN", 7.62)
sb.stub_net(U1, 27, "MCU_BOOT", 7.62)
# Left side sensor & GNSS signals
sb.stub_net(U1, 4, "I2C_SDA", 7.62)
sb.stub_net(U1, 5, "I2C_SCL", 7.62)
sb.stub_net(U1, 6, "MAG_INT", 7.62)
sb.stub_net(U1, 7, "IMU_INT1", 7.62)
sb.stub_net(U1, 8, "SENS_RST", 7.62)
sb.stub_net(U1, 17, "GNSS1_RX", 7.62)
sb.stub_net(U1, 18, "GNSS1_TX", 7.62)
sb.stub_net(U1, 19, "GNSS1_PPS", 7.62)
sb.stub_net(U1, 20, "GNSS2_RX", 7.62)
sb.stub_net(U1, 21, "GNSS2_TX", 7.62)
sb.stub_net(U1, 22, "GNSS2_PPS", 7.62)
sb.stub_net(U1, 39, "LED_RTK_IO", 7.62)
sb.stub_net(U1, 38, "LED_HDG_IO", 7.62)
# Right side USB, Debug, Isolated Bus & ADC signals
sb.stub_net(U1, 37, "UART0_TX", 7.62)
sb.stub_net(U1, 36, "UART0_RX", 7.62)
sb.stub_net(U1, 13, "ESP_USBDM", 7.62)
sb.stub_net(U1, 14, "ESP_USBDP", 7.62)
sb.stub_net(U1, 31, "VIN_ADC", 7.62)
sb.stub_net(U1, 32, "NMEA0183_RX", 7.62)
sb.stub_net(U1, 33, "NMEA0183_TX", 7.62)
sb.stub_net(U1, 34, "CAN_RX", 7.62)
sb.stub_net(U1, 35, "CAN_TX", 7.62)
# Explicitly mark Octal PSRAM (35,36,37 = pins 28,29,30), strapping (15,16,26), and unused GPIOs as NC
sb.mark_nc(U1, 9, 10, 11, 12, 15, 16, 23, 24, 25, 26, 28, 29, 30)

# MCU Decoupling, EN RC & BOOT Button
C12 = sb.add_comp("C12", "Device:C", "10uF", FP_C0805, 317.50, 40.64, 0)
sb.stub_net(C12, 1, "+3V3"); sb.stub_net(C12, 2, "GND")
C13 = sb.add_comp("C13", "Device:C", "100nF", FP_C0603, 335.28, 40.64, 0)
sb.stub_net(C13, 1, "+3V3"); sb.stub_net(C13, 2, "GND")

R4 = sb.add_comp("R4", "Device:R", "10k", FP_R0603, 317.50, 73.66, 0)
sb.stub_net(R4, 1, "+3V3"); sb.stub_net(R4, 2, "MCU_EN")
C14 = sb.add_comp("C14", "Device:C", "1uF", FP_C0603, 317.50, 96.52, 0)
sb.stub_net(C14, 1, "MCU_EN"); sb.stub_net(C14, 2, "GND")
SW1 = sb.add_comp("SW1", "Switch:SW_Push", "RESET", FP_SW, 342.90, 96.52, 90)
sb.stub_net(SW1, 1, "MCU_EN"); sb.stub_net(SW1, 2, "GND")

R5 = sb.add_comp("R5", "Device:R", "10k", FP_R0603, 317.50, 129.54, 0)
sb.stub_net(R5, 1, "+3V3"); sb.stub_net(R5, 2, "MCU_BOOT")
SW2 = sb.add_comp("SW2", "Switch:SW_Push", "BOOT", FP_SW, 342.90, 149.86, 90)
sb.stub_net(SW2, 1, "MCU_BOOT"); sb.stub_net(SW2, 2, "GND")

# Status LEDs & UART0 Header
R6 = sb.add_comp("R6", "Device:R", "1k", FP_R0603, 472.44, 38.10, 0)
sb.stub_net(R6, 1, "LED_RTK_IO"); sb.stub_net(R6, 2, "LED_RTK_A")
D7 = sb.add_comp("D7", "Device:LED", "RTK_FIX", FP_LED0805, 472.44, 58.42, 90)
sb.stub_net(D7, 2, "LED_RTK_A"); sb.stub_net(D7, 1, "GND")

R7 = sb.add_comp("R7", "Device:R", "1k", FP_R0603, 497.84, 38.10, 0)
sb.stub_net(R7, 1, "LED_HDG_IO"); sb.stub_net(R7, 2, "LED_HDG_A")
D8 = sb.add_comp("D8", "Device:LED", "HDG_VALID", FP_LED0805, 497.84, 58.42, 90)
sb.stub_net(D8, 2, "LED_HDG_A"); sb.stub_net(D8, 1, "GND")

J6 = sb.add_comp("J6", "Connector:Conn_01x04_Pin", "UART0_DBG", "Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical", 538.48, 45.72, 180)
sb.stub_net(J6, 1, "+3V3")
sb.stub_net(J6, 2, "UART0_TX")
sb.stub_net(J6, 3, "UART0_RX")
sb.stub_net(J6, 4, "GND")

# USB Type-C 16P
J2 = sb.add_comp("J2", "Connector:USB_C_Receptacle_USB2.0_16P", "USB_C_16P", FP_USBC, 525.78, 129.54, 180)
# Note: with rot=180 on USB_C_Receptacle_USB2.0_16P, pins on right (15.24, y) move to left (cx - 15.24)!
sb.stub_net(J2, "A4", "VBUS_USB") # A4, A9, B4, B9 share same pin pos
sb.stub_net(J2, "A5", "USB_CC1")
sb.stub_net(J2, "B5", "USB_CC2")
sb.stub_net(J2, "A6", "USB_DP_CON")
sb.stub_net(J2, "B6", "USB_DP_CON")
sb.stub_net(J2, "A7", "USB_DM_CON")
sb.stub_net(J2, "B7", "USB_DM_CON")
sb.stub_net(J2, "A1", "GND") # A1, A12, B1, B12 share same pin pos
sb.stub_net(J2, "SH", "GND")
sb.mark_nc(J2, "A8", "B8")

C15 = sb.add_comp("C15", "Device:C", "4.7uF", FP_C0603, 561.34, 114.30, 0)
sb.stub_net(C15, 1, "VBUS_USB"); sb.stub_net(C15, 2, "GND")
R8 = sb.add_comp("R8", "Device:R", "5.1k", FP_R0603, 474.98, 106.68, 0)
sb.stub_net(R8, 1, "USB_CC1"); sb.stub_net(R8, 2, "GND")
R9 = sb.add_comp("R9", "Device:R", "5.1k", FP_R0603, 492.76, 106.68, 0)
sb.stub_net(R9, 1, "USB_CC2"); sb.stub_net(R9, 2, "GND")
R10 = sb.add_comp("R10", "Device:R", "22R", FP_R0603, 474.98, 152.40, 90)
sb.stub_net(R10, 1, "ESP_USBDP"); sb.stub_net(R10, 2, "USB_DP_CON")
R11 = sb.add_comp("R11", "Device:R", "22R", FP_R0603, 474.98, 167.64, 90)
sb.stub_net(R11, 1, "ESP_USBDM"); sb.stub_net(R11, 2, "USB_DM_CON")

# ==============================================================================
# SECTION 3: DUAL L1+L5 CARRIER-PHASE GNSS (MOVING-BASELINE SATELLITE COMPASS)
# ==============================================================================
sb.add_box("3. DUAL L1+L5 GNSS SATELLITE COMPASS (TAU1201 / LC29H COMPATIBLE)", 15.24, 144.78, 284.48, 396.24)

def build_gnss_channel(idx, u_ref, title_val, cy_base, pps_r_lc, pps_r_tau, c_bulk, c_dec, fb_ref, c_rf, l_bias, ufl_ref, sma_ref):
    U = sb.add_comp(u_ref, "LowPriceCompass_Lib:LC29H_TAU1201", title_val, "RF_GPS:ublox_NEO", 116.84, cy_base, 0)
    sb.stub_net(U, 23, "+3V3_SENS")
    sb.stub_net(U, 22, "+3V3_SENS")
    for gp in (10, 12, 13, 24):
        sb.stub_net(U, gp, "GND")
    sb.stub_net(U, 20, f"GNSS{idx}_TX")
    sb.stub_net(U, 21, f"GNSS{idx}_RX")
    sb.stub_net(U, 3, f"GNSS{idx}_PPS_LC")
    sb.stub_net(U, 7, f"GNSS{idx}_PPS_TAU")
    sb.stub_net(U, 15, f"GNSS{idx}_TXD2")
    sb.stub_net(U, 16, f"GNSS{idx}_RXD2")
    sb.stub_net(U, 9, f"GNSS{idx}_VDDRF")
    sb.stub_net(U, 11, f"GNSS{idx}_RFIN")
    sb.mark_nc(U, 8, 1, 2, 4, 14, 5, 6, 17, 18, 19)

    # PPS selector 0R (LC29H default populated, TAU1201 DNP)
    RLC = sb.add_comp(pps_r_lc, "Device:R", "0R", FP_R0603, 53.34, cy_base - 12.70, 90)
    sb.stub_net(RLC, 1, f"GNSS{idx}_PPS"); sb.stub_net(RLC, 2, f"GNSS{idx}_PPS_LC")
    RTAU = sb.add_comp(pps_r_tau, "Device:R", "0R_DNP", FP_R0603, 53.34, cy_base + 2.54, 90, dnp=True)
    sb.stub_net(RTAU, 1, f"GNSS{idx}_PPS"); sb.stub_net(RTAU, 2, f"GNSS{idx}_PPS_TAU")

    # Decoupling
    CB = sb.add_comp(c_bulk, "Device:C", "10uF", FP_C0603, 53.34, cy_base + 22.86, 0)
    sb.stub_net(CB, 1, "+3V3_SENS"); sb.stub_net(CB, 2, "GND")
    CD = sb.add_comp(c_dec, "Device:C", "100nF", FP_C0603, 71.12, cy_base + 22.86, 0)
    sb.stub_net(CD, 1, "+3V3_SENS"); sb.stub_net(CD, 2, "GND")

    # Active Antenna Bias-Tee + Dual RF Connectors (U.FL + Edge SMA)
    FB = sb.add_comp(fb_ref, "Device:FerriteBead", "120R", FP_L0603, 175.26, cy_base - 17.78, 90)
    sb.stub_net(FB, 1, f"GNSS{idx}_VDDRF"); sb.stub_net(FB, 2, f"GNSS{idx}_BIAS")
    CRF = sb.add_comp(c_rf, "Device:C", "100pF", FP_C0603, 200.66, cy_base - 5.08, 0)
    sb.stub_net(CRF, 1, f"GNSS{idx}_BIAS"); sb.stub_net(CRF, 2, "GND")
    LB = sb.add_comp(l_bias, "Device:L", "47nH", FP_L0603, 220.98, cy_base - 5.08, 0)
    sb.stub_net(LB, 1, f"GNSS{idx}_BIAS"); sb.stub_net(LB, 2, f"GNSS{idx}_RFIN")

    JUFL = sb.add_comp(ufl_ref, "Connector:Conn_Coaxial", f"UFL_ANT{idx}", FP_UFL, 241.30, cy_base + 15.24, 0)
    sb.stub_net(JUFL, 1, f"GNSS{idx}_RFIN"); sb.stub_net(JUFL, 2, "GND")
    JSMA = sb.add_comp(sma_ref, "Connector:Conn_Coaxial", f"SMA_ANT{idx}", FP_SMA, 266.70, cy_base + 15.24, 0)
    sb.stub_net(JSMA, 1, f"GNSS{idx}_RFIN"); sb.stub_net(JSMA, 2, "GND")

build_gnss_channel(1, "U2", "TAU1201/LC29H_MASTER", 203.20, "R12", "R13", "C16", "C17", "FB1", "C18", "L2", "J7", "J3")
build_gnss_channel(2, "U3", "TAU1201/LC29H_ROVER",  317.50, "R14", "R15", "C19", "C20", "FB2", "C21", "L3", "J8", "J4")

# Moving-Baseline UART2 cross-link resistors (populated for LC29H(EA), DNP for TAU1201)
R16 = sb.add_comp("R16", "Device:R", "0R_MB", FP_R0603, 185.42, 365.76, 90)
sb.stub_net(R16, 1, "GNSS1_TXD2"); sb.stub_net(R16, 2, "GNSS2_RXD2")
R17 = sb.add_comp("R17", "Device:R", "0R_MB", FP_R0603, 236.22, 365.76, 90)
sb.stub_net(R17, 1, "GNSS2_TXD2"); sb.stub_net(R17, 2, "GNSS1_RXD2")

# ==============================================================================
# SECTION 4: NON-MAGNETIC PENINSULA — 6-AXIS IMU + 3-AXIS AMR MAG + R&D SOCKET
# ==============================================================================
sb.add_box("4. NON-MAGNETIC PENINSULA: LSM6DS3TR-C + MMC5983MA + R&D HEADER", 294.64, 187.96, 579.12, 269.24)

R18 = sb.add_comp("R18", "Device:R", "4.7k", FP_R0603, 314.96, 213.36, 0)
sb.stub_net(R18, 1, "+3V3_SENS"); sb.stub_net(R18, 2, "I2C_SDA")
R19 = sb.add_comp("R19", "Device:R", "4.7k", FP_R0603, 335.28, 213.36, 0)
sb.stub_net(R19, 1, "+3V3_SENS"); sb.stub_net(R19, 2, "I2C_SCL")

U4 = sb.add_comp("U4", "Sensor_Motion:LSM6DS3", "LSM6DS3TR-C", "Package_LGA:LGA-14_3x2.5mm_P0.5mm_LayoutBorder3x4y", 388.62, 231.14, 0)
sb.stub_net(U4, 5, "+3V3_SENS"); sb.stub_net(U4, 8, "+3V3_SENS")
sb.stub_net(U4, 12, "+3V3_SENS")
sb.stub_net(U4, 6, "GND") # Pin 7 shares (0, -15.24)
sb.stub_net(U4, 1, "IMU_SA0"); sb.stub_net(U4, 2, "IMU_SA0"); sb.stub_net(U4, 3, "GND")
sb.stub_net(U4, 13, "I2C_SCL"); sb.stub_net(U4, 14, "I2C_SDA")
sb.stub_net(U4, 4, "IMU_INT1")
sb.mark_nc(U4, 9, 10, 11)
C22 = sb.add_comp("C22", "Device:C", "100nF", FP_C0603, 314.96, 251.46, 0)
sb.stub_net(C22, 1, "+3V3_SENS"); sb.stub_net(C22, 2, "GND")
R24 = sb.add_comp("R24", "Device:R", "10k", FP_R0603, 335.28, 251.46, 0)
sb.stub_net(R24, 1, "IMU_SA0"); sb.stub_net(R24, 2, "GND")

U5 = sb.add_comp("U5", "LowPriceCompass_Lib:MMC5983MA", "MMC5983MA", "Package_LGA:LGA-16_3x3mm_P0.5mm", 464.82, 231.14, 0)
sb.stub_net(U5, 2, "+3V3_SENS"); sb.stub_net(U5, 13, "+3V3_SENS")
sb.stub_net(U5, 4, "+3V3_SENS")
sb.stub_net(U5, 9, "GND"); sb.stub_net(U5, 11, "GND")
sb.stub_net(U5, 1, "I2C_SCL"); sb.stub_net(U5, 16, "I2C_SDA")
sb.stub_net(U5, 15, "MAG_INT")
sb.stub_net(U5, 10, "MAG_CAP")
sb.mark_nc(U5, 3, 5, 6, 7, 8, 12, 14)

C23 = sb.add_comp("C23", "Device:C", "1uF", FP_C0603, 505.46, 213.36, 0)
sb.stub_net(C23, 1, "+3V3_SENS"); sb.stub_net(C23, 2, "GND")
C24 = sb.add_comp("C24", "Device:C", "100nF", FP_C0603, 520.70, 213.36, 0)
sb.stub_net(C24, 1, "+3V3_SENS"); sb.stub_net(C24, 2, "GND")
C25 = sb.add_comp("C25", "Device:C", "10uF_CAP", FP_C0603, 505.46, 251.46, 0)
sb.stub_net(C25, 1, "MAG_CAP"); sb.stub_net(C25, 2, "GND")

# R&D Hand-Solder Breakout Header (compatible with BNO085 / QMC5883 module)
J9 = sb.add_comp("J9", "Connector:Conn_01x06_Socket", "R&D_IMU_MOD", "Connector_PinSocket_2.54mm:PinSocket_1x06_P2.54mm_Vertical", 558.80, 238.76, 0)
sb.stub_net(J9, 1, "+3V3_SENS")
sb.stub_net(J9, 2, "GND")
sb.stub_net(J9, 3, "I2C_SCL")
sb.stub_net(J9, 4, "I2C_SDA")
sb.stub_net(J9, 5, "IMU_INT1")
sb.stub_net(J9, 6, "SENS_RST")

# ==============================================================================
# SECTION 5: GALVANICALLY ISOLATED NMEA2000 (CAN) & NMEA0183 (RS-422) + MECH
# ==============================================================================
sb.add_box("5. GALVANICALLY ISOLATED NMEA2000 (CAN) & NMEA0183 (RS-422)", 294.64, 274.32, 579.12, 373.38)

PS1 = sb.add_comp("PS1", "Converter_DCDC_Isolated:MEE1S0505SC", "B0505S-1WR3", "Converter_DCDC:Converter_DCDC_Murata_MEE1SxxxxSC_THT", 327.66, 302.26, 0)
sb.stub_net(PS1, 2, "+5V"); sb.stub_net(PS1, 1, "GND")
sb.stub_net(PS1, 4, "ISO_5V"); sb.stub_net(PS1, 3, "ISO_GND")
C26 = sb.add_comp("C26", "Device:C", "4.7uF", FP_C0805, 304.80, 332.74, 0)
sb.stub_net(C26, 1, "+5V"); sb.stub_net(C26, 2, "GND")
C27 = sb.add_comp("C27", "Device:C", "10uF", FP_C0805, 325.12, 332.74, 0)
sb.stub_net(C27, 1, "ISO_5V"); sb.stub_net(C27, 2, "ISO_GND")
C28 = sb.add_comp("C28", "Device:C", "100nF", FP_C0603, 342.90, 332.74, 0)
sb.stub_net(C28, 1, "ISO_5V"); sb.stub_net(C28, 2, "ISO_GND")

# Isolated CAN (NMEA2000)
U9 = sb.add_comp("U9", "Isolator:ISO7721D", "ISO7721DR", FP_SOIC8, 383.54, 297.18, 0)
sb.stub_net(U9, 1, "+3V3"); sb.stub_net(U9, 4, "GND")
sb.stub_net(U9, 2, "CAN_RX"); sb.stub_net(U9, 3, "CAN_TX")
sb.stub_net(U9, 8, "ISO_5V"); sb.stub_net(U9, 5, "ISO_GND")
sb.stub_net(U9, 6, "ISO_CAN_TX"); sb.stub_net(U9, 7, "ISO_CAN_RX")

C29 = sb.add_comp("C29", "Device:C", "100nF", FP_C0603, 304.80, 358.14, 0)
sb.stub_net(C29, 1, "+3V3"); sb.stub_net(C29, 2, "GND")
C30 = sb.add_comp("C30", "Device:C", "100nF", FP_C0603, 320.04, 358.14, 0)
sb.stub_net(C30, 1, "ISO_5V"); sb.stub_net(C30, 2, "ISO_GND")

U11 = sb.add_comp("U11", "Interface_CAN_LIN:TJA1051T", "TJA1051T", FP_SOIC8, 439.42, 297.18, 0)
sb.stub_net(U11, 3, "ISO_5V"); sb.stub_net(U11, 2, "ISO_GND")
sb.stub_net(U11, 1, "ISO_CAN_TX"); sb.stub_net(U11, 4, "ISO_CAN_RX")
sb.stub_net(U11, 8, "ISO_GND")
sb.stub_net(U11, 7, "N2K_CANH"); sb.stub_net(U11, 6, "N2K_CANL")
sb.mark_nc(U11, 5)

C31 = sb.add_comp("C31", "Device:C", "100nF", FP_C0603, 335.28, 358.14, 0)
sb.stub_net(C31, 1, "ISO_5V"); sb.stub_net(C31, 2, "ISO_GND")

JP1 = sb.add_comp("JP1", "Connector:Conn_01x02_Pin", "120R_TERM", "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical", 482.60, 289.56, 0)
sb.stub_net(JP1, 1, "N2K_CANH"); sb.stub_net(JP1, 2, "N2K_TERM_MID")
R20 = sb.add_comp("R20", "Device:R", "120R", FP_R0805, 505.46, 292.10, 0)
sb.stub_net(R20, 1, "N2K_TERM_MID"); sb.stub_net(R20, 2, "N2K_CANL")

D9 = sb.add_comp("D9", "Diode:SM712_SOT23", "SM712", FP_SOT23, 482.60, 312.42, 0)
sb.stub_net(D9, 1, "N2K_CANH"); sb.stub_net(D9, 2, "N2K_CANL"); sb.stub_net(D9, 3, "ISO_GND")

J5 = sb.add_comp("J5", "Connector:Screw_Terminal_01x05", "NMEA2000", FP_TB5, 558.80, 302.26, 0)
sb.stub_net(J5, 1, "N2K_SHIELD")
sb.stub_net(J5, 2, "N2K_NET_S")
sb.stub_net(J5, 3, "ISO_GND")
sb.stub_net(J5, 4, "N2K_CANH")
sb.stub_net(J5, 5, "N2K_CANL")

C32 = sb.add_comp("C32", "Device:C", "4.7nF/2kV", FP_C1206, 525.78, 292.10, 0)
sb.stub_net(C32, 1, "N2K_SHIELD"); sb.stub_net(C32, 2, "ISO_GND")
R21 = sb.add_comp("R21", "Device:R", "4.7k", FP_R0603, 525.78, 314.96, 0)
sb.stub_net(R21, 1, "N2K_NET_S"); sb.stub_net(R21, 2, "ISO_GND")

# Isolated RS-422 (NMEA0183)
U10 = sb.add_comp("U10", "Isolator:ISO7721D", "ISO7721DR", FP_SOIC8, 383.54, 337.82, 0)
sb.stub_net(U10, 1, "+3V3"); sb.stub_net(U10, 4, "GND")
sb.stub_net(U10, 2, "NMEA0183_RX"); sb.stub_net(U10, 3, "NMEA0183_TX")
sb.stub_net(U10, 8, "ISO_5V"); sb.stub_net(U10, 5, "ISO_GND")
sb.stub_net(U10, 6, "ISO_422_TX"); sb.stub_net(U10, 7, "ISO_422_RX")

C33 = sb.add_comp("C33", "Device:C", "100nF", FP_C0603, 350.52, 358.14, 0)
sb.stub_net(C33, 1, "+3V3"); sb.stub_net(C33, 2, "GND")
C34 = sb.add_comp("C34", "Device:C", "100nF", FP_C0603, 365.76, 358.14, 0)
sb.stub_net(C34, 1, "ISO_5V"); sb.stub_net(C34, 2, "ISO_GND")

U12 = sb.add_comp("U12", "Interface_UART:ADM3490ExR", "MAX490ESA", FP_SOIC8, 439.42, 345.44, 0)
sb.stub_net(U12, 1, "ISO_5V"); sb.stub_net(U12, 4, "ISO_GND")
sb.stub_net(U12, 3, "ISO_422_TX"); sb.stub_net(U12, 2, "ISO_422_RX")
sb.stub_net(U12, 5, "RS422_TXP"); sb.stub_net(U12, 6, "RS422_TXN")
sb.stub_net(U12, 8, "RS422_RXP"); sb.stub_net(U12, 7, "RS422_RXN")

C35 = sb.add_comp("C35", "Device:C", "100nF", FP_C0603, 469.90, 358.14, 0)
sb.stub_net(C35, 1, "ISO_5V"); sb.stub_net(C35, 2, "ISO_GND")
R22 = sb.add_comp("R22", "Device:R", "10k", FP_R0603, 487.68, 358.14, 0)
sb.stub_net(R22, 1, "ISO_5V"); sb.stub_net(R22, 2, "RS422_RXP")
R23 = sb.add_comp("R23", "Device:R", "10k", FP_R0603, 505.46, 358.14, 0)
sb.stub_net(R23, 1, "RS422_RXN"); sb.stub_net(R23, 2, "ISO_GND")
D10 = sb.add_comp("D10", "Diode:SM712_SOT23", "SM712", FP_SOT23, 495.30, 335.28, 0)
sb.stub_net(D10, 1, "RS422_TXP"); sb.stub_net(D10, 2, "RS422_TXN"); sb.stub_net(D10, 3, "ISO_GND")

J10 = sb.add_comp("J10", "Connector:Screw_Terminal_01x05", "NMEA0183_422", FP_TB5, 558.80, 350.52, 0)
sb.stub_net(J10, 1, "RS422_TXP")
sb.stub_net(J10, 2, "RS422_TXN")
sb.stub_net(J10, 3, "RS422_RXP")
sb.stub_net(J10, 4, "RS422_RXN")
sb.stub_net(J10, 5, "ISO_GND")

# Non-magnetic M3 Mounting Holes
for idx, hx in enumerate([25.40, 45.72, 66.04, 86.36], start=1):
    sb.add_comp(f"H{idx}", "Mechanical:MountingHole", "M3_NonMag", "MountingHole:MountingHole_3.2mm_M3", hx, 381.00, 0)

# --- Assemble .kicad_sch ---
lib_syms_str = "\n".join("    " + serialize_sexp(node, 4) for node in sb.lib_symbols.values())

sch_text = f'''(kicad_sch
  (version 20260101)
  (generator "eeschema")
  (generator_version "10.0")
  (uuid {ROOT_UUID})
  (paper "A2")
  (title_block
    (title "LowPriceCompass - Dual-GNSS Moving-Baseline + 9-Axis Mag Hybrid Marine Compass")
    (date "2026-11-24")
    (rev "v1.0")
    (company "LowPriceCompass Open Marine Hardware")
    (comment 1 "MCU: ESP32-S3-WROOM-1-N16R8 (Wi-Fi + BLE 5.0 + Native USB)")
    (comment 2 "GNSS: 2x TAU1201 / LC29H L1+L5 Carrier-Phase | IMU+Mag: LSM6DS3TR-C + MMC5983MA")
    (comment 3 "Isolated NMEA2000 (CAN) + Isolated NMEA0183 (RS-422) | 9-36V Marine Input")
  )
  (lib_symbols
{lib_syms_str}
  )
{chr(10).join(sb.graphics)}
{chr(10).join(sb.wires)}
{chr(10).join(sb.labels)}
{chr(10).join(sb.no_connects)}
{chr(10).join(sb.instances)}
  (sheet_instances
    (path "/" (page "1"))
  )
)
'''

with open(SCH_PATH, 'w', encoding='utf-8') as f:
    f.write(sch_text)

print("Schematic generated:", SCH_PATH)
