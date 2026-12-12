#!/usr/bin/env sh
# Assemble a self-contained Windows distribution folder.
#
# Copies tr4mpass.exe plus every non-system DLL it transitively needs into
# an output directory, so the result runs on a machine without MSYS2 or
# MinGW installed. Run from an MSYS2/MINGW shell after `make`.
#
# Usage: sh scripts/package-win.sh [outdir]   (default: dist)
set -eu

out=${1:-dist}
exe=tr4mpass.exe

[ -f "$exe" ] || { echo "error: $exe not found -- run make first" >&2; exit 1; }
command -v ldd >/dev/null 2>&1 || { echo "error: ldd not available (needs MSYS2)" >&2; exit 1; }

rm -rf "$out"
mkdir -p "$out"
cp "$exe" "$out/"
[ -f tr4mpass-gui.exe ] && cp tr4mpass-gui.exe "$out/"
[ -f start.ps1 ] && cp start.ps1 "$out/"

# ldd resolves the whole dependency closure. Anything living outside the
# Windows system directories is a MinGW/MSYS2 DLL that must ship next to
# the executable; the rest (kernel32, ucrtbase, ws2_32, ...) is part of
# Windows itself.
for bin in "$exe" tr4mpass-gui.exe; do
    [ -f "$bin" ] || continue
    ldd "$bin" | awk '{print $3}' | grep '^/' | while read -r dll; do
        case "$dll" in
            /c/WINDOWS/*|/c/Windows/*) ;;
            *) cp -f "$dll" "$out/" ;;
        esac
    done
done

# Short readme so the folder/zip is self-explanatory.
version=$(sed -n 's/.*define TR4MPASS_VERSION "\(.*\)"/\1/p' include/tr4mpass.h)
cat > "$out/README.txt" <<EOF
tr4mpass $version -- Windows x64 (MinGW-w64 / UCRT64)
=====================================================

Run from this folder; every DLL the executable needs is next to it,
so nothing has to be installed and no WSL/MSYS2 shell is required.

  tr4mpass.exe --help         list options
  tr4mpass.exe --version      print the version
  tr4mpass.exe --detect-only  detect a connected device

tr4mpass-gui.exe is a window front-end for the same tool: it detects
the device, runs a bypass and shows the log in the window. Double-click
it (or tr4mpass.exe) -- no terminal is needed.

Or run start.ps1 (next to this README) for a guided launch: it finds
the exe, detects the device, walks you through DFU mode if nothing is
found, and then starts the tool.

Keep tr4mpass.exe and the DLLs together: moving the exe alone will
fail with a missing-DLL error.

USB notes
---------
Path A (checkm8, A5-A11) needs the Apple USB driver bound to the
device in DFU mode. If detection fails, install the Apple USB driver
(or replace usbdk/libusbK with libusb's WinUSB via Zadig) -- see
docs/WINDOWS.md in the source tree for details.

Sources and licence
-------------------
See the repository this build came from. Use only on devices you
own or are authorised to test.
EOF

echo "packaged $(ls "$out" | wc -l | tr -d ' ') files into $out/"
