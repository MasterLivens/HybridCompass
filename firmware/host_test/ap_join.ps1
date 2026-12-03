<#
  Join - or leave - the device's own soft-AP from Windows, in one command.

  The bench normally has no router in the loop: the device IS the network, it sits on
  192.168.4.1 and serves the Web UI there. Joining it drops whatever Wi-Fi the laptop was
  on, so plug in Ethernet first if you still need the office network (or use -Leave to go
  back afterwards).

      powershell.exe -ExecutionPolicy Bypass -File host_test/ap_join.ps1              # join
      powershell.exe -ExecutionPolicy Bypass -File host_test/ap_join.ps1 -Leave       # back to the office AP
      powershell.exe -ExecutionPolicy Bypass -File host_test/ap_join.ps1 -Forget      # delete the profile

  After a successful join:  http://192.168.4.1/   and
      python host_test/net_check.py 192.168.4.1 8

  Why this script builds the profile by hand instead of `netsh wlan connect ssid=...`:
  Windows has no "connect with this passphrase" verb at all - a profile must exist first.
  And this Windows build REJECTS a profile carrying a plaintext passphrase
  (`<protected>false</protected> + <keyValue>` -> "配置文件格式错误 0x80001"), so the key is
  supplied the other legal way: keyType=networkKey with the raw WPA2 PMK, which for a
  passphrase PSK is PBKDF2-HMAC-SHA1(passphrase, ssid, 4096, 32 bytes). Same bits the AP
  derives, so the 4-way handshake completes normally; the passphrase itself is never
  written to disk.
#>
param(
    [string]$Ssid  = 'HCbench',
    [string]$Key   = 'bench1234',
    [string]$Back  = 'LivensOffice2_5G',
    [string]$Iface = 'WLAN 2',
    [switch]$Leave,
    [switch]$Forget
)
$ErrorActionPreference = 'Stop'

if ($Forget) {
    netsh wlan delete profile name=$Ssid
    exit 0
}
if ($Leave) {
    netsh wlan disconnect
    Start-Sleep 1
    netsh wlan connect name=$Back ssid=$Back | Out-Null
    Start-Sleep 6
    netsh wlan show interfaces | Select-String 'SSID|状态|波段|通道'
    exit 0
}

# ---- profile: WPA2-PSK expressed as the raw PMK (see the header note) -------------
$pbkdf = New-Object System.Security.Cryptography.Rfc2898DeriveBytes(
              $Key, [System.Text.Encoding]::UTF8.GetBytes($Ssid), 4096,
              [System.Security.Cryptography.HashAlgorithmName]::SHA1)
$pmkHex = (($pbkdf.GetBytes(32) | ForEach-Object { $_.ToString('X2') }) -join '')
$ssidHex = (([System.Text.Encoding]::UTF8.GetBytes($Ssid) | ForEach-Object { $_.ToString('X2') }) -join '')

$xml = @"
<?xml version="1.0"?>
<WLANProfile xmlns="http://www.microsoft.com/networking/WLAN/profile/v1">
    <name>$Ssid</name>
    <SSIDConfig><SSID><hex>$ssidHex</hex><name>$Ssid</name></SSID></SSIDConfig>
    <connectionType>ESS</connectionType>
    <connectionMode>manual</connectionMode>
    <MSM><security>
        <authEncryption>
            <authentication>WPA2PSK</authentication>
            <encryption>AES</encryption>
            <useOneX>false</useOneX>
        </authEncryption>
        <sharedKey>
            <keyType>networkKey</keyType>
            <protected>false</protected>
            <keyMaterial>$pmkHex</keyMaterial>
        </sharedKey>
    </security></MSM>
</WLANProfile>
"@

$tmp = Join-Path $env:TEMP ("hc_ap_" + $Ssid + ".xml")
[System.IO.File]::WriteAllText($tmp, $xml)          # UTF-8 without BOM: netsh rejects a BOM
netsh wlan add profile filename="$tmp"

# ---- join ------------------------------------------------------------------------
netsh wlan connect name=$Ssid ssid=$Ssid

# The link comes up at layer 2 in ~2 s, but the device's DHCP lease can take longer; ask
# for one explicitly rather than sitting on the stale office address.
$ip = ''
for ($i = 0; $i -lt 6; $i++) {
    Start-Sleep 3
    $ip = (Get-NetIPAddress -AddressFamily IPv4 -InterfaceAlias $Iface -ErrorAction SilentlyContinue |
           Where-Object { $_.IPAddress -like '192.168.4.*' } |
           Select-Object -First 1).IPAddress
    if ($ip) { break }
    if ($i -eq 2) { ipconfig /release $Iface | Out-Null; ipconfig /renew $Iface | Out-Null }
}

netsh wlan show interfaces | Select-String 'SSID|BSSID|状态|波段|通道|无线电'
"device lease on '$Iface': " + $(if ($ip) { $ip } else { "NONE - the AP's DHCP did not answer" })
if (-not $ip) {
"  check the device log for a 'sta <mac> associated' line, then:
      python host_test/udp_tool.py cmd 192.168.4.1 IP      (works even before DHCP settles)
     arp -a 192.168.4.1"
} else {
"`nnext:  python host_test/net_check.py 192.168.4.1 8      and   http://192.168.4.1/"
}
