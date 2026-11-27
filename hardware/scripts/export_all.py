import os, subprocess, zipfile

HW_DIR = r'd:\Work\LowPriceCompass\hardware'
FAB_DIR = os.path.join(HW_DIR, 'fab')
GBR_DIR = os.path.join(FAB_DIR, 'gerbers')
os.makedirs(GBR_DIR, exist_ok=True)

SCRATCH = r'C:\Users\HP\.gemini\antigravity\brain\16989b45-b314-479e-b247-722db81a07ba\scratch'
KCLI = r'D:\Program Files\KiCad\10.0\bin\kicad-cli.exe'
PCB_PATH = os.path.join(HW_DIR, 'LowPriceCompass.kicad_pcb')

env = os.environ.copy()
env['KICAD_CONFIG_HOME'] = os.path.join(SCRATCH, 'kicad_cfg')
env['KICAD10_3DMODEL_DIR'] = r'D:\Program Files\KiCad\10.0\share\kicad\3dmodels'

# 1. Export Gerbers + Drill for JLCPCB
subprocess.run([
    KCLI, 'pcb', 'export', 'gerbers',
    '--layers', 'F.Cu,B.Cu,F.Paste,B.Paste,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts',
    '--no-x2', '--subtract-soldermask',
    '-o', GBR_DIR + os.sep, PCB_PATH
], env=env, check=True)

subprocess.run([
    KCLI, 'pcb', 'export', 'drill',
    '--format', 'excellon', '--excellon-units', 'mm', '--generate-map', '--map-format', 'gerberx2',
    '-o', GBR_DIR + os.sep, PCB_PATH
], env=env, check=True)

zip_path = os.path.join(FAB_DIR, 'LowPriceCompass_Gerbers_JLCPCB.zip')
with zipfile.ZipFile(zip_path, 'w', zipfile.ZIP_DEFLATED) as zf:
    for fn in sorted(os.listdir(GBR_DIR)):
        fp = os.path.join(GBR_DIR, fn)
        if os.path.isfile(fp):
            zf.write(fp, fn)
print("Created Gerber ZIP:", zip_path)

# 2. Export Pick-and-Place POS CSV
pos_path = os.path.join(FAB_DIR, 'LowPriceCompass_POS.csv')
subprocess.run([
    KCLI, 'pcb', 'export', 'pos', '--format', 'csv', '--units', 'mm', '--side', 'both', '--exclude-dnp',
    '-o', pos_path, PCB_PATH
], env=env, check=True)
print("Created POS CSV:", pos_path)

# 3. Export 2D PCB PDF (All copper + silk + edge)
pcb_pdf = os.path.join(HW_DIR, 'LowPriceCompass_PCB_Layout.pdf')
subprocess.run([
    KCLI, 'pcb', 'export', 'pdf',
    '--layers', 'F.Cu,B.Cu,F.SilkS,Edge.Cuts',
    '--include-border-title',
    '-o', pcb_pdf, PCB_PATH
], env=env, check=True)
print("Created PCB PDF:", pcb_pdf)

# 4. Export 3D Renders (Top straight, Isometric angled, Bottom)
r_top = os.path.join(HW_DIR, 'LowPriceCompass_3D_Top.png')
r_iso = os.path.join(HW_DIR, 'LowPriceCompass_3D_Iso.png')
r_bot = os.path.join(HW_DIR, 'LowPriceCompass_3D_Bottom.png')

subprocess.run([
    KCLI, 'pcb', 'render', '--side', 'top', '--width', '1800', '--height', '1400',
    '--quality', 'high', '-o', r_top, PCB_PATH
], env=env, check=True)

subprocess.run([
    KCLI, 'pcb', 'render', '--rotate', '-35,0,25', '--width', '1800', '--height', '1400',
    '--quality', 'high', '-o', r_iso, PCB_PATH
], env=env, check=True)

subprocess.run([
    KCLI, 'pcb', 'render', '--side', 'bottom', '--width', '1800', '--height', '1400',
    '--quality', 'high', '-o', r_bot, PCB_PATH
], env=env, check=True)

print("3D Renders exported successfully!")
