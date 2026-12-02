#!/usr/bin/env python3
"""Package a real, unsigned arm64 iPhone .app; never sign or upload it."""
from pathlib import Path
import os
import plistlib
import stat
import struct
import sys
import zipfile


def package(app: Path, output: Path) -> None:
    app = app.resolve(strict=True)
    if not app.is_dir() or app.suffix != '.app':
        raise ValueError('Expected an iPhone .app directory')
    with (app / 'Info.plist').open('rb') as f:
        info = plistlib.load(f)
    executable = info.get('CFBundleExecutable', '')
    if not executable or Path(executable).name != executable:
        raise ValueError('Invalid CFBundleExecutable')
    if info.get('CFBundlePackageType') != 'APPL':
        raise ValueError('Expected APPL bundle')
    if info.get('CFBundleSupportedPlatforms') != ['iPhoneOS']:
        raise ValueError('Expected a device build, not a simulator build')
    binary = app / executable
    with binary.open('rb') as f:
        header = f.read(32)
    if len(header) < 32:
        raise ValueError('Truncated Mach-O executable')
    magic, cpu_type, _, file_type = struct.unpack('<IIII', header[:16])
    if magic != 0xFEEDFACF or cpu_type != 0x0100000C or file_type != 2:
        raise ValueError('Expected an arm64 Mach-O executable from Xcode')
    if output.resolve().is_relative_to(app):
        raise ValueError('IPA output must be outside the app bundle')
    output.parent.mkdir(parents=True, exist_ok=True)
    prefix = Path('Payload') / app.name
    with zipfile.ZipFile(output, 'w', zipfile.ZIP_DEFLATED) as z:
        for path in sorted(app.rglob('*')):
            relative = (prefix / path.relative_to(app)).as_posix()
            if path.is_symlink():
                entry = zipfile.ZipInfo(relative)
                entry.create_system = 3
                entry.external_attr = (stat.S_IFLNK | 0o777) << 16
                z.writestr(entry, os.readlink(path))
            else:
                z.write(path, relative)
    with zipfile.ZipFile(output) as z:
        bad = z.testzip()
        if bad:
            raise ValueError(f'IPA CRC failure: {bad}')
        if f'Payload/{app.name}/{executable}' not in z.namelist():
            raise ValueError('IPA lacks its executable')
    print(f'Created unsigned IPA: {output} ({output.stat().st_size} bytes)')
    print('Not installed or signed. Sign locally using AltServer on Windows or Xcode.')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        raise SystemExit('usage: package-ipa.py path/to/App.app output.ipa')
    package(Path(sys.argv[1]), Path(sys.argv[2]))
