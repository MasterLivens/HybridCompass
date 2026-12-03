import os, pathlib, subprocess, zipfile

HW_DIR = pathlib.Path(__file__).resolve().parent.parent
FAB_DIR = HW_DIR / "fab"
GBR_DIR = FAB_DIR / "gerbers"
GBR_DIR.mkdir(parents=True, exist_ok=True)

KCLI = r"D:\Program Files\KiCad\10.0\bin\kicad-cli.exe"
SCH_PATH = str(HW_DIR / "LowPriceCompass.kicad_sch")
PCB_PATH = str(HW_DIR / "LowPriceCompass.kicad_pcb")

env = os.environ.copy()
env["KICAD10_3DMODEL_DIR"] = r"D:\Program Files\KiCad\10.0\share\kicad\3dmodels"

# 1. Export Gerbers + Drill for JLCPCB
for f in GBR_DIR.glob("*"):
    if f.is_file():
        f.unlink()

subprocess.run([
    KCLI, "pcb", "export", "gerbers",
    "--layers", "F.Cu,B.Cu,F.Paste,B.Paste,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts",
    "--subtract-soldermask",
    "-o", str(GBR_DIR) + os.sep, PCB_PATH
], env=env, check=True)

subprocess.run([
    KCLI, "pcb", "export", "drill",
    "--format", "excellon", "--excellon-units", "mm", "--generate-map", "--map-format", "gerberx2",
    "-o", str(GBR_DIR) + os.sep, PCB_PATH
], env=env, check=True)

zip_path = FAB_DIR / "LowPriceCompass_Gerbers_JLCPCB.zip"
with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as zf:
    for fp in sorted(GBR_DIR.iterdir()):
        if fp.is_file():
            zf.write(fp, fp.name)
print("Created Gerber ZIP:", zip_path)

# 2. Export Pick-and-Place POS CSV
pos_path = FAB_DIR / "LowPriceCompass_POS.csv"
subprocess.run([
    KCLI, "pcb", "export", "pos", "--format", "csv", "--units", "mm", "--side", "both", "--exclude-dnp",
    "-o", str(pos_path), PCB_PATH
], env=env, check=True)
print("Created POS CSV:", pos_path)

# 3. Export Schematic PDF & 2D PCB PDF
subprocess.run([KCLI, "sch", "export", "pdf", "-o", str(HW_DIR / "LowPriceCompass_Schematic.pdf"), SCH_PATH], env=env, check=True)
subprocess.run([
    KCLI, "pcb", "export", "pdf",
    "--layers", "F.Cu,B.Cu,F.SilkS,Edge.Cuts",
    "--include-border-title",
    "-o", str(HW_DIR / "LowPriceCompass_PCB_Layout.pdf"), PCB_PATH
], env=env, check=True)
print("Created Schematic & PCB PDFs")

# 4. Export 3D Renders (Top straight, Isometric angled, Bottom)
for args, out_name in [
    (["--side", "top"], "LowPriceCompass_3D_Top.png"),
    (["--rotate", "-35,0,25"], "LowPriceCompass_3D_Iso.png"),
    (["--side", "bottom"], "LowPriceCompass_3D_Bottom.png"),
]:
    subprocess.run([
        KCLI, "pcb", "render", *args, "--width", "1800", "--height", "1400",
        "--quality", "high", "-o", str(HW_DIR / out_name), PCB_PATH
    ], env=env, check=True)

print("3D Renders exported successfully!")
