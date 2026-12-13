# Codex 2026-12-05. One command, no ESP-IDF shell setup required.
param([string]$Port = 'COM6', [int]$Seconds = 1200, [string]$Label = 'static')
$capturePython = 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe'
if (-not (Test-Path -LiteralPath $capturePython)) {
    throw 'ESP-IDF Python not found. Run host_test/record_gnss.py with Python + pyserial.'
}
& $capturePython (Join-Path $PSScriptRoot 'host_test\record_gnss.py') --port $Port --seconds $Seconds --label $Label
exit $LASTEXITCODE
