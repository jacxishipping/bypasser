tr4mpass 0.2.0 -- Windows x64 (MinGW-w64 / UCRT64)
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
