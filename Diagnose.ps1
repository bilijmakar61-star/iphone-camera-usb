$ErrorActionPreference = 'Continue'
$OutputEncoding = [Console]::OutputEncoding = [Text.UTF8Encoding]::new()
$os = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
Write-Host ('Windows build: ' + $os.CurrentBuild + '.' + $os.UBR + ' / ' + $os.DisplayVersion)
Write-Host 'Apple USB devices:'
Get-PnpDevice -PresentOnly | Where-Object { $_.FriendlyName -match 'Apple iPhone|Apple Mobile Device' } | Format-Table Status,Class,FriendlyName
Write-Host 'Apple services:'
Get-Service | Where-Object { $_.Name -match 'Apple|MobileDevice' -or $_.DisplayName -match 'Apple Mobile' } | Format-Table Status,Name,DisplayName
Write-Host 'Apple usbmux listener (127.0.0.1:27015):'
Get-NetTCPConnection -LocalPort 27015 -State Listen -ErrorAction SilentlyContinue | Format-Table LocalAddress,LocalPort
Write-Host 'Camera COM registration:'
Get-ItemProperty 'HKLM:\SOFTWARE\Classes\CLSID\{194A4301-880B-49D1-A945-28F304F26901}\InprocServer32' -ErrorAction SilentlyContinue | Select-Object '(default)',ThreadingModel | Format-List
$test = Join-Path $PSScriptRoot 'bin\CameraTests.exe'
if (-not (Test-Path -LiteralPath $test)) { $test = Join-Path $PSScriptRoot 'CameraTests.exe' }
& $test --diagnose
Write-Host 'If usbmux is not ready: install/open Apple Devices, unlock iPhone, confirm Trust, reconnect cable.'
