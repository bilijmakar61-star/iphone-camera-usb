#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
# Compile only, without signing or installation. Requires macOS + Xcode.
xcodebuild -project iPhoneCamera.xcodeproj -scheme iPhoneCamera \
  -configuration Release -sdk iphoneos -destination 'generic/platform=iOS' \
  -derivedDataPath build CODE_SIGNING_ALLOWED=NO CODE_SIGNING_REQUIRED=NO CODE_SIGN_IDENTITY="" build
printf '\nUnsigned app: %s/build/Build/Products/Release-iphoneos/iPhoneCamera.app\n' "$PWD"
printf 'Package: python3 package-ipa.py build/Build/Products/Release-iphoneos/iPhoneCamera.app ../dist/iPhoneCamera-unsigned.ipa\n'
printf 'Sign/install with Xcode on Mac or locally with AltServer on Windows (see NO_MAC.txt).\n'
