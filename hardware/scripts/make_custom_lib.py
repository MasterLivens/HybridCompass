import os, re, uuid, math

SYM_DIR = r'D:\Program Files\KiCad\10.0\share\kicad\symbols'
HW_DIR = r'd:\Work\LowPriceCompass\hardware'
os.makedirs(HW_DIR, exist_ok=True)

def u():
    return str(uuid.uuid4())

def grid(val):
    # Snap to 1.27mm (50 mil) / 2.54mm grid
    return round(round(val / 1.27) * 1.27, 2)

# --- 1. Build custom project symbol library LowPriceCompass_Lib.kicad_sym ---
def make_pin(ptype, name, num, x, y, angle, length=2.54):
    return f'''      (pin {ptype} line
        (at {x} {y} {angle})
        (length {length})
        (name "{name}" (effects (font (size 1.27 1.27))))
        (number "{num}" (effects (font (size 1.27 1.27))))
      )'''

gnss_pins = [
    # Left side: UART1, PPS, UART2_MB, control (pins pointing right -> angle 0 at x=-15.24)
    make_pin('output', 'TXD1', '20', -15.24, 10.16, 0),
    make_pin('input', 'RXD1', '21', -15.24, 7.62, 0),
    make_pin('output', 'PPS_LC29H', '3', -15.24, 5.08, 0),
    make_pin('output', 'PPS_TAU', '7', -15.24, 2.54, 0),
    make_pin('output', 'TXD2_MB', '15', -15.24, -2.54, 0),
    make_pin('input', 'RXD2_MB', '16', -15.24, -5.08, 0),
    make_pin('input', '~{RESET}', '8', -15.24, -10.16, 0),
    make_pin('bidirectional', 'WAKEUP', '1', -15.24, -12.70, 0),
    make_pin('bidirectional', 'FWD_RSV', '2', -15.24, -15.24, 0),
    make_pin('bidirectional', 'EXTINT', '4', -15.24, -17.78, 0),
    # Right side: RF & unused (pins pointing left -> angle 180 at x=15.24)
    make_pin('power_out', 'VDD_RF', '9', 15.24, 10.16, 180),
    make_pin('input', 'RF_IN', '11', 15.24, 5.08, 180),
    make_pin('output', 'LNA_EN', '14', 15.24, 0.0, 180),
    make_pin('bidirectional', 'D_SEL1', '5', 15.24, -5.08, 180),
    make_pin('bidirectional', 'D_SEL2', '6', 15.24, -7.62, 180),
    make_pin('bidirectional', 'RSV17', '17', 15.24, -10.16, 180),
    make_pin('bidirectional', 'SDA_RSV', '18', 15.24, -12.70, 180),
    make_pin('bidirectional', 'SCL_RSV', '19', 15.24, -15.24, 180),
    # Top side: Power (angle 270 at y=17.78)
    make_pin('power_in', 'VCC', '23', -2.54, 17.78, 270),
    make_pin('power_in', 'V_BCKP', '22', 2.54, 17.78, 270),
    # Bottom side: GND (angle 90 at y=-22.86)
    make_pin('power_in', 'GND', '10', -5.08, -22.86, 90),
    make_pin('passive', 'GND12', '12', -2.54, -22.86, 90),
    make_pin('passive', 'GND13', '13', 2.54, -22.86, 90),
    make_pin('passive', 'GND24', '24', 5.08, -22.86, 90),
]

mmc_pins = [
    # Left side: I2C & CS
    make_pin('input', 'SCL', '1', -12.70, 5.08, 0),
    make_pin('bidirectional', 'SDA', '16', -12.70, 2.54, 0),
    make_pin('input', '~{CS}', '4', -12.70, -2.54, 0),
    # Right side: INT, CAP, NCs
    make_pin('output', 'INT', '15', 12.70, 5.08, 180),
    make_pin('passive', 'CAP', '10', 12.70, 0.0, 180),
    make_pin('no_connect', 'NC3', '3', 12.70, -2.54, 180),
    make_pin('no_connect', 'SDO', '5', 12.70, -5.08, 180),
    make_pin('no_connect', 'NC6', '6', 12.70, -7.62, 180),
    make_pin('no_connect', 'NC7', '7', -12.70, -5.08, 0),
    make_pin('no_connect', 'NC8', '8', -12.70, -7.62, 0),
    make_pin('no_connect', 'NC12', '12', -12.70, -10.16, 0),
    make_pin('no_connect', 'NC14', '14', 12.70, -10.16, 180),
    # Top: VDD, VDDIO
    make_pin('power_in', 'VDD', '2', -2.54, 12.70, 270),
    make_pin('power_in', 'VDDIO', '13', 2.54, 12.70, 270),
    # Bottom: GND
    make_pin('power_in', 'GND', '9', -2.54, -15.24, 90),
    make_pin('passive', 'GND11', '11', 2.54, -15.24, 90),
]

custom_lib_txt = f'''(kicad_symbol_lib
  (version 20231120)
  (generator "kicad_symbol_editor")
  (generator_version "10.0")
  (symbol "LC29H_TAU1201"
    (exclude_from_sim no)
    (in_bom yes)
    (on_board yes)
    (property "Reference" "U" (at 0 19.05 0) (effects (font (size 1.27 1.27))))
    (property "Value" "LC29H_TAU1201" (at 0 -24.13 0) (effects (font (size 1.27 1.27))))
    (property "Footprint" "RF_GPS:ublox_NEO" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
    (property "Datasheet" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
    (symbol "LC29H_TAU1201_0_1"
      (rectangle (start -12.7 15.24) (end 12.7 -20.32) (stroke (width 0.254) (type default)) (fill (type background)))
    )
    (symbol "LC29H_TAU1201_1_1"
{chr(10).join(gnss_pins)}
    )
  )
  (symbol "MMC5983MA"
    (exclude_from_sim no)
    (in_bom yes)
    (on_board yes)
    (property "Reference" "U" (at 0 13.97 0) (effects (font (size 1.27 1.27))))
    (property "Value" "MMC5983MA" (at 0 -16.51 0) (effects (font (size 1.27 1.27))))
    (property "Footprint" "Package_LGA:LGA-16_3x3mm_P0.5mm" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
    (property "Datasheet" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
    (symbol "MMC5983MA_0_1"
      (rectangle (start -10.16 10.16) (end 10.16 -12.70) (stroke (width 0.254) (type default)) (fill (type background)))
    )
    (symbol "MMC5983MA_1_1"
{chr(10).join(mmc_pins)}
    )
  )
)
'''

with open(os.path.join(HW_DIR, 'LowPriceCompass_Lib.kicad_sym'), 'w', encoding='utf-8') as f:
    f.write(custom_lib_txt)

sym_lib_table = '''(sym_lib_table
  (version 7)
  (lib (name "LowPriceCompass_Lib")(type "KiCad")(uri "${KIPRJMOD}/LowPriceCompass_Lib.kicad_sym")(options "")(descr "Custom symbols for LowPriceCompass"))
)
'''
with open(os.path.join(HW_DIR, 'sym-lib-table'), 'w', encoding='utf-8') as f:
    f.write(sym_lib_table)

print("Custom symbol library written successfully.")
