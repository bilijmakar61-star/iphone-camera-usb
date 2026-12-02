iPhone Camera USB — prototype source
====================================

iOS camera -> hardware H.264 SDR -> Apple usbmux over USB -> Windows
Media Foundation H.264 decoder -> NV12 -> MF Virtual Camera COM source.
Default target 3840x2160/30; also 1920x1080/30 and /60. No screen capture,
audio, recording, video servers, filters, or accounts in the camera app.

Requires iOS 17.4 or newer for explicit hardware encoder validation.

iOS compilation passed with Xcode 16.4 / iPhoneOS 18.5.
Verified build: https://github.com/bilijmakar61-star/iphone-camera-usb/actions/runs/46859583683

This is an unverified hardware prototype. Windows source/IPC/codec unit
tests passed locally. Live iPhone capture, end-to-end USB and OBS/Discord
compatibility have NOT been verified. An unsigned IPA is NOT installed
or signed merely because the build succeeds.

An installed-camera integration test also passed for all three modes:
Windows Frame Server -> enumerated camera -> asynchronous Source Reader,
with synthetic NV12 frames supplied over the local pipe. After installation,
close the receiver and run bin\CameraSystemProbe.exe to repeat this check.
This does not validate the iPhone, USB video, or sustained frame rates.

Build iOS: Actions -> Build iPhone Camera IPA -> Run workflow, then download
the unsigned IPA artifact. Only public repositories are allowed by this
workflow. No Apple credentials are used by GitHub. Sign and install on
Windows using AltServer (see NO_MAC.txt), or use Xcode on your own Mac.

Build Windows: powershell -ExecutionPolicy Bypass -File .\Build.ps1
This downloads a pinned free LLVM-MinGW toolchain and runs the unit tests.
Then run Install.cmd once as administrator to install/register the DLL.
Apple mobile device components are required separately for USB transport.

NO_MAC.txt contains the Windows installation route in Russian.
ARCHITECTURE.txt documents the protocol and first-party references.
No local device diagnostics, attached user requests, credentials, or
prebuilt Windows executables are part of this source repository.
New source code is MIT licensed; third-party notices are included.
