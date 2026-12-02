$ErrorActionPreference = 'Stop'
try {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    if (-not ([Security.Principal.WindowsPrincipal]$identity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        $p = Start-Process powershell.exe -Verb RunAs -WindowStyle Hidden -Wait -PassThru -ArgumentList ('-NoProfile -ExecutionPolicy Bypass -File "' + $PSCommandPath + '"')
        exit $p.ExitCode
    }
    if (Get-Process iPhoneCamera -ErrorAction SilentlyContinue) { throw 'Закройте iPhone Camera и приложения, использующие её.' }
    $target = [IO.Path]::GetFullPath((Join-Path $env:ProgramFiles 'iPhoneCamera'))
    $expected = [IO.Path]::Combine([IO.Path]::GetFullPath($env:ProgramFiles),'iPhoneCamera')
    if ($target -ne $expected) { throw 'Неверный путь установки' }
    $dll = Join-Path $target 'iPhoneCameraSource.dll'
    if (Test-Path -LiteralPath $dll) {
        $p = Start-Process (Join-Path $env:windir 'System32\regsvr32.exe') -ArgumentList ('/u /s "' + $dll + '"') -WindowStyle Hidden -Wait -PassThru
        if ($p.ExitCode) { throw 'Не удалось отменить регистрацию камеры' }
    }
    $link = Join-Path ([Environment]::GetFolderPath('CommonPrograms')) 'iPhone Camera.lnk'
    if (Test-Path -LiteralPath $link) { Remove-Item -LiteralPath $link }
    # Remove only the known application files; leave any user-added files intact.
    foreach ($name in @('iPhoneCamera.exe','iPhoneCameraSource.dll','CameraTests.exe','Uninstall.cmd','Uninstall.ps1','Diagnose.cmd','Diagnose.ps1','README.txt','NO_MAC.txt','THIRD_PARTY.txt','LICENSE.txt')) {
        $file = Join-Path $target $name
        if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file -Force }
    }
    Add-Type -AssemblyName System.Windows.Forms
    [Windows.Forms.MessageBox]::Show('Программа и COM-регистрация удалены. В папке установки могут остаться лицензии.','iPhone Camera') | Out-Null
} catch {
    Add-Type -AssemblyName System.Windows.Forms
    [Windows.Forms.MessageBox]::Show($_.Exception.Message,'Удаление iPhone Camera') | Out-Null
    exit 1
}
