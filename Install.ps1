$ErrorActionPreference = 'Stop'
try {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $admin = ([Security.Principal.WindowsPrincipal]$identity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if (-not $admin) {
        $process = Start-Process powershell.exe -Verb RunAs -WindowStyle Hidden -Wait -PassThru -ArgumentList ('-NoProfile -ExecutionPolicy Bypass -File "' + $PSCommandPath + '"')
        exit $process.ExitCode
    }
    $build = [int](Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').CurrentBuild
    if ($build -lt 22000) { throw 'Для этой версии требуется Windows 11 (сборка 22000 или новее).' }
    if (-not [Environment]::Is64BitProcess -or $env:PROCESSOR_ARCHITECTURE -ne 'AMD64') { throw 'Этот пакет предназначен для Windows x64.' }
    if (Get-Process iPhoneCamera -ErrorAction SilentlyContinue) { throw 'Закройте iPhone Camera перед установкой.' }
    $destination = Join-Path $env:ProgramFiles 'iPhoneCamera'
    New-Item -ItemType Directory -Force -Path $destination | Out-Null
    foreach ($name in @('iPhoneCamera.exe','iPhoneCameraSource.dll','CameraTests.exe')) {
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot ('bin\' + $name)) -Destination (Join-Path $destination $name) -Force
    }
    foreach ($name in @('Uninstall.cmd','Uninstall.ps1','Diagnose.cmd','Diagnose.ps1','README.txt','NO_MAC.txt','THIRD_PARTY.txt','LICENSE.txt')) {
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) -Destination (Join-Path $destination $name) -Force
    }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'licenses') -Destination $destination -Recurse -Force
    $register = Start-Process (Join-Path $env:windir 'System32\regsvr32.exe') -ArgumentList ('/s "' + (Join-Path $destination 'iPhoneCameraSource.dll') + '"') -WindowStyle Hidden -Wait -PassThru
    if ($register.ExitCode) { throw ('Регистрация COM-источника не удалась: ' + $register.ExitCode) }
    $shell = New-Object -ComObject WScript.Shell
    $shortcut = $shell.CreateShortcut((Join-Path ([Environment]::GetFolderPath('CommonPrograms')) 'iPhone Camera.lnk'))
    $shortcut.TargetPath = Join-Path $destination 'iPhoneCamera.exe'
    $shortcut.WorkingDirectory = $destination
    $shortcut.Save()
    Add-Type -AssemblyName System.Windows.Forms
    [Windows.Forms.MessageBox]::Show('Установлено. Запустите iPhone Camera из меню «Пуск». Для подключения также нужны Apple Devices и приложение на iPhone.','iPhone Camera') | Out-Null
} catch {
    Add-Type -AssemblyName System.Windows.Forms
    [Windows.Forms.MessageBox]::Show($_.Exception.Message,'Установка iPhone Camera') | Out-Null
    exit 1
}
