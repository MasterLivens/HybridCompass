# Build/flash helper for Git Bash users: ESP-IDF's idf.py refuses to run while
# MSYSTEM is set, so we clear it and load the PowerShell profile first.
#
# Called from Git Bash like this (named parameters, so order cannot go wrong):
#   powershell.exe -ExecutionPolicy Bypass -File idf.ps1 -Action build
#   powershell.exe -ExecutionPolicy Bypass -File idf.ps1 -Action flash -Port COMx
#   powershell.exe -ExecutionPolicy Bypass -File idf.ps1 -Action flash -Port COMx -Overlay local
# $Action = build | flash | monitor | dfu (flash+monitor) | size | clean | reconfigure
#
# -Overlay <name> builds with sdkconfig.<name>.defaults on top of
# sdkconfig.defaults (e.g. -Overlay local for the bench AP credentials, which are
# git-ignored). Each overlay gets its OWN sdkconfig and build directory, and that
# is not cosmetic: ESP-IDF treats an existing sdkconfig entry as authoritative, so
# an overlay silently does nothing once the opposite value has been written into
# sdkconfig by an earlier build. The overlay file also carries
# 'source "sdkconfig.defaults"' because PowerShell mangles a semicolon passed in
# -D SDKCONFIG_DEFAULTS="a;b"; passing both files as ONE cmake argument is what
# actually survives, and passing the overlay alone would drop the 16 MB flash size
# and the custom partition table (idf.py would build an image for a 2 MB part).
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

$defaults = 'sdkconfig.defaults'
$cfgfile = 'sdkconfig'
$bdir = 'build'
$kfiles = @('Kconfig.projbuild', 'main/Kconfig.projbuild', 'sdkconfig.defaults')
if ($Overlay -ne "") {
    $ofile = "sdkconfig.$Overlay.defaults"
    if (-not (Test-Path $ofile)) {
        Write-Host "ERROR: no $ofile - create it (it starts with 'source \`"sdkconfig.defaults\`"') or drop -Overlay"
        exit 2
    }
    $defaults = "sdkconfig.defaults;$ofile"
    $cfgfile = "sdkconfig.$Overlay"
    $bdir = "build_$Overlay"
    $kfiles += $ofile
}
Write-Host "config: SDKCONFIG=$cfgfile  DEFAULTS=$defaults  build dir $bdir/"
$idfArgs = @('-B', $bdir, '-D', "SDKCONFIG=$cfgfile", '-D', "SDKCONFIG_DEFAULTS=$defaults")

# A changed Kconfig/defaults that is newer than the generated sdkconfig must be
# re-configured, or idf.py compiles against the OLD symbol set: '#if CONFIG_HC_NEW'
# silently evaluates to 0 and the feature is simply absent from the running image -
# no error, no warning, and the host-side syntax sweep cannot see it either. This has
# been hit repeatedly, so it is now automatic.
if ($Action -notin @('clean', 'reconfigure')) {
    $newest = (Get-ChildItem $kfiles -ErrorAction SilentlyContinue |
               Sort-Object LastWriteTime -Descending | Select-Object -First 1)
    if ($newest -and ((-not (Test-Path $cfgfile)) -or
                     $newest.LastWriteTime -gt (Get-Item $cfgfile).LastWriteTime)) {
        Write-Host "$($newest.Name) is newer than $cfgfile - reconfiguring first"
        idf.py @idfArgs reconfigure
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
}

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
