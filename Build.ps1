param([string]$ToolchainPath = '', [switch]$SkipTests)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if (-not $ToolchainPath) {
    $cache = Join-Path $root 'work\toolchain'
    $ToolchainPath = Join-Path $cache 'llvm-mingw-20261117-ucrt-x86_64'
    if (-not (Test-Path (Join-Path $ToolchainPath 'bin\clang++.exe'))) {
        New-Item -ItemType Directory -Force -Path $cache | Out-Null
        $archive = Join-Path $cache 'llvm-mingw.zip'
        Write-Host 'Downloading portable LLVM-MinGW (191 MB, free, no system installation)...'
        Invoke-WebRequest 'https://github.com/mstorsjo/llvm-mingw/releases/download/20261117/llvm-mingw-20261117-ucrt-x86_64.zip' -OutFile $archive -UseBasicParsing
        $expected = '4D002E330A0F703625AA5CCBC37E96F8F824413E163BFC7336774AABD2C3A412'
        if ((Get-FileHash -Algorithm SHA256 -LiteralPath $archive).Hash -ne $expected) { throw 'Toolchain SHA-256 mismatch' }
        Expand-Archive -LiteralPath $archive -DestinationPath $cache -Force
    }
}
$compiler = Join-Path $ToolchainPath 'bin\clang++.exe'
if (-not (Test-Path -LiteralPath $compiler)) { throw "Compiler not found: $compiler" }
$bin = Join-Path $root 'bin'
New-Item -ItemType Directory -Force -Path $bin | Out-Null
$flags = @('-std=c++20','-O2','-Wall','-Wextra','-DUNICODE','-D_UNICODE','-D_WIN32_WINNT=0x0A00','-static')
$media = @('-lmfplat','-lmfuuid','-lmf','-lole32','-loleaut32','-luuid','-ladvapi32')
& $compiler @flags '-Wno-microsoft-exception-spec' '-Wno-dll-attribute-on-redeclaration' '-shared' (Join-Path $root 'windows\source.cpp') '-o' (Join-Path $bin 'iPhoneCameraSource.dll') @media '-lksuser' '-lmfsensorgroup'
if ($LASTEXITCODE) { throw 'Virtual camera build failed' }
& $compiler @flags '-mwindows' '-municode' (Join-Path $root 'windows\app.cpp') '-o' (Join-Path $bin 'iPhoneCamera.exe') @media '-lws2_32' '-lgdi32' '-luser32' '-lcomctl32' '-lwmcodecdspuuid'
if ($LASTEXITCODE) { throw 'Windows application build failed' }
& $compiler @flags '-municode' (Join-Path $root 'tests\windows-tests.cpp') '-o' (Join-Path $bin 'CameraTests.exe') @media '-lws2_32' '-lwmcodecdspuuid'
if ($LASTEXITCODE) { throw 'Test runner build failed' }
& $compiler @flags '-municode' (Join-Path $root 'tests\system-probe.cpp') '-o' (Join-Path $bin 'CameraSystemProbe.exe') @media '-lmfreadwrite' '-lws2_32'
if ($LASTEXITCODE) { throw 'Installed camera probe build failed' }
# Run CameraSystemProbe.exe separately after Install.cmd, with the receiver closed.
# It starts a temporary session camera and sends synthetic frames through Frame Server.
if (-not $SkipTests) { & (Join-Path $bin 'CameraTests.exe'); if ($LASTEXITCODE) { throw 'Windows tests failed' } }
Write-Host "Built: $bin"
