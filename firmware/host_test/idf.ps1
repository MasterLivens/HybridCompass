# Build/flash helper for Git Bash users: ESP-IDF's idf.py refuses to run while
# MSYSTEM is set, so we clear it and load the PowerShell profile first.
#
# Called from Git Bash like this (named parameters, so order cannot go wrong):
#   powershell.exe -ExecutionPolicy Bypass -File host_test/idf.ps1 -Action build
#   powershell.exe -ExecutionPolicy Bypass -File host_test/idf.ps1 -Action build -Overlay wifi
#   powershell.exe -ExecutionPolicy Bypass -File host_test/idf.ps1 -Action flash -Port COM6 -Overlay wifi
# $Action = build | flash | monitor | dfu (flash+monitor) | size | clean | reconfigure
#
# The Wi-Fi configuration gets its OWN sdkconfig and build directory. That is not
# cosmetic: ESP-IDF treats an existing sdkconfig entry as authoritative, so an
# overlay silently does nothing once "# CONFIG_HC_ENABLE_WIFI is not set" has been
# written into sdkconfig by an earlier build. Separate files make the two
# configurations reproducible.
param(
    [Parameter(Position = 0)]
    [string]$Action = "build",
    [Parameter(Position = 1)]
    [string]$Port = "",
    [Parameter(Position = 2)]
    [string]$Overlay = ""
)

$env:MSYSTEM = $null
$env:PYTHONUTF8 = '1'
. 'C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1'
Set-Location $PSScriptRoot
Set-Location ..

$defaults = 'sdkconfig.defaults'
$cfgfile = 'sdkconfig'
$bdir = 'build'
if ($Overlay -eq "wifi") {
    # The overlay is additive: passing it alone would drop the 16 MB flash size
    # and the custom partition table from sdkconfig.defaults.
    $defaults = 'sdkconfig.defaults;sdkconfig.wifi.defaults'
    $cfgfile = 'sdkconfig.wifi'
    $bdir = 'build_wifi'
}
Write-Host "config: SDKCONFIG=$cfgfile  DEFAULTS=$defaults  build dir $bdir/"
$idfArgs = @('-B', $bdir, '-D', "SDKCONFIG=$cfgfile", '-D', "SDKCONFIG_DEFAULTS=$defaults")

if ($Port -ne "") {
    $idfArgs += @('-p', $Port)
}

switch ($Action) {
    "build"       { idf.py @idfArgs build }
    "flash"       { idf.py @idfArgs flash }
    "monitor"     { idf.py @idfArgs monitor }
    "dfu"         { idf.py @idfArgs flash monitor }
    "size"        { idf.py @idfArgs size-components }
    "clean"       { idf.py @idfArgs fullclean }
    "reconfigure" { idf.py @idfArgs reconfigure }
    default       { idf.py @idfArgs $Action }
}
exit $LASTEXITCODE
