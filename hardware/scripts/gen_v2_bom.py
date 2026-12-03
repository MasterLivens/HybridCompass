import csv, pathlib

fab_dir = pathlib.Path(__file__).resolve().parent.parent / "fab"

# Exclude hand-soldered THT / Edge-clamp / Stamp-hole parts unsupported in JLC Economical reflow SMT
exclude_refs = {"J9", "J6", "JP1", "U2", "U3", "J1", "J3", "J4", "J5", "J10", "PS1"}

cpl_rows = []
with open(fab_dir / "LowPriceCompass_POS.csv", "r", encoding="utf-8") as f:
    for r in csv.DictReader(f):
        ref = r["Ref"].strip()
        if ref in exclude_refs:
            continue
        x = float(r["PosX"])
        y = float(r["PosY"])
        rot = (float(r["Rot"]) + 360.0) % 360.0
        layer = "Top" if r["Side"].strip().lower() == "top" else "Bottom"
        cpl_rows.append([ref, f"{x:.4f}", f"{y:.4f}", layer, f"{rot:.1f}"])

cpl_v2 = fab_dir / "LowPriceCompass_JLC_Economical_CPL_v2.csv"
with open(cpl_v2, "w", encoding="utf-8-sig", newline="") as f:
    w = csv.writer(f)
    w.writerow(["Designator", "Mid X", "Mid Y", "Layer", "Rotation"])
    w.writerows(cpl_rows)

# Verified Pure-SMD Economical BOM (PCB v1.1)
bom_rows = [
    ["ESP32-S3-WROOM-1-N16R8", "U1", "SMD", "C2913202"],
    ["LSM6DS3TR-C", "U4", "LGA-14_2.5x3", "C967633"],
    ["MMC5983MA", "U5", "LGA-16_3x3", "C404329"],
    ["XL7015E1", "U6", "TO-252-5", "C73013"],
    ["AMS1117-3.3", "U7", "SOT-223", "C6186"],
    ["AP2112K-3.3TRG1", "U8", "SOT-23-5", "C51118"],
    ["ISO7721DR", "U9,U10", "SOIC-8", "C366164"],
    ["TJA1051T/3", "U11", "SOP-8", "C5342108"],
    ["SP490EEN-L/TR", "U12", "SOP-8", "C19128"],
    ["SWPA6045S470MT", "L1", "SMD_6x6x4.5mm", "C36414"],
    ["SDCL1608C47NJTDF", "L2,L3", "0603", "C29683"],
    ["GZ1608D121TF", "FB1,FB2", "0603", "C12391"],
    ["SMBJ33CA", "D1", "SMB", "C294912"],
    ["SS210", "D2,D3,D4,D5", "SMA", "C14996"],
    ["CDSOT23-SM712", "D9,D10", "SOT-23", "C404012"],
    ["BSMD1812-050-60V", "F1", "1812", "C883142"],
    ["KT-0805G", "D6", "0805", "C2297"],
    ["KT-0805B", "D7", "0805", "C2293"],
    ["KT-0805Y", "D8", "0805", "C2296"],
    ["RVT1J470M0810", "C1", "SMD_D8xL10.5mm", "C72524"],
    ["RVT1C101M0605", "C4", "SMD_D6.3xL5.4mm", "C970684"],
    ["CL21B104KCFNNNE", "C2", "0805", "C28233"],
    ["CC0603KRX7R9BB104", "C3,C5,C8,C11,C13,C17,C20,C22,C24,C28,C29,C30,C31,C33,C34,C35", "0603", "C14663"],
    ["CL10A106KP8NNNC", "C16,C19,C25", "0603", "C19702"],
    ["CL21A106KAYNNNE", "C6,C9,C12,C27", "0805", "C15850"],
    ["CL21A226MAQNNNE", "C7,C10", "0805", "C45783"],
    ["CL10A475KO8NNNC", "C15", "0603", "C19666"],
    ["CL21A475KAQNNNE", "C26", "0805", "C1779"],
    ["CL10A105KB8NNNC", "C14,C23", "0603", "C15849"],
    ["CL10C101JB8NNNC", "C18,C21", "0603", "C14858"],
    ["1206B472K202NT", "C32", "1206", "C41017"],
    ["0603WAF1003T5E", "R1", "0603", "C25803"],
    ["0603WAF1002T5E", "R4,R5,R22,R23,R24,R25", "0603", "C25804"],
    ["0603WAF3301T5E", "R26", "0603", "C22978"],
    ["0603WAF5101T5E", "R8,R9", "0603", "C23186"],
    ["0603WAF4701T5E", "R2,R18,R19,R21", "0603", "C23162"],
    ["0603WAF1001T5E", "R3,R6,R7", "0603", "C21190"],
    ["0603WAF220JT5E", "R10,R11", "0603", "C23345"],
    ["0603WAF0000T5E", "R13,R15,R28,R29,R30,R32", "0603", "C21189"],
    ["0805W8F1200T5E", "R20", "0805", "C17437"],
    ["K2-1102SP-C4SC-04", "SW1,SW2", "SMD_6x6mm", "C127509"],
    ["TYPE-C-31-M-12", "J2", "SMD", "C165948"],
    ["U.FL-R-SMT-1", "J7,J8", "SMD", "C88374"],
]

bom_refs = {d.strip() for _, des, _, _ in bom_rows for d in des.split(",")}
cpl_refs = {r[0] for r in cpl_rows}
assert bom_refs == cpl_refs, f"Parity error: {bom_refs ^ cpl_refs}"

bom_v2 = fab_dir / "LowPriceCompass_JLC_Economical_BOM_v2.csv"
with open(bom_v2, "w", encoding="utf-8", newline="\n") as f:
    w = csv.writer(f)
    w.writerow(["Comment", "Designator", "Footprint", "嘉立创元件编号"])
    w.writerows(bom_rows)

print(f"Generated {bom_v2.name} ({len(bom_rows)} rows) & {cpl_v2.name} ({len(cpl_rows)} pure-SMD refs)!")
