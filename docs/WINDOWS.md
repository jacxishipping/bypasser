# Building tr4mpass on Windows

tr4mpass builds and runs natively on Windows -- no WSL required. The build
uses [MSYS2](https://www.msys2.org/) with the **MinGW-w64 UCRT64** toolchain,
which produces a normal `tr4mpass.exe` that links against the Windows CRT and
WinSock.

> The exe runs anywhere: once built, the distribution folder in `dist/`
> contains every DLL it needs, so it does not require MSYS2 on the target
> machine.

## 1. Install MSYS2

Download and install MSYS2 from <https://www.msys2.org/> (default location
`C:\msys64`).

## 2. Install the toolchain and libraries

Open the **MSYS2 UCRT64** shell (not MSYS, not MINGW32) and run:

```bash
pacman -Syu                                   # may ask you to close the window, then rerun
pacman -S --needed base-devel mingw-w64-ucrt-x86_64-toolchain \
    mingw-w64-ucrt-x86_64-pkgconf \
    mingw-w64-ucrt-x86_64-libusb \
    mingw-w64-ucrt-x86_64-libimobiledevice \
    mingw-w64-ucrt-x86_64-libirecovery \
    mingw-w64-ucrt-x86_64-libplist \
    mingw-w64-ucrt-x86_64-openssl \
    mingw-w64-ucrt-x86_64-curl \
    mingw-w64-ucrt-x86_64-libssh2
```

## 3. Build

```bash
cd /c/path/to/tr4mpass
make            # builds tr4mpass.exe
make test       # hardware-independent unit tests
./tr4mpass.exe --help
```

## 4. Package a standalone folder

```bash
make dist
```

This creates `dist/` containing `tr4mpass.exe` plus every non-system DLL it
depends on, `tr4mpass-gui.exe` (see below), `start.ps1` (the guided launcher,
see below), and a `README.txt`.
Copy that folder to any 64-bit Windows 10/11 machine and run `tr4mpass.exe`
-- nothing else needs to be installed.

To also produce a ready-to-ship archive:

```bash
make zip        # dist/tr4mpass-<version>-windows-x64.zip
```

To ship a single executable instead of a folder:

```bash
make onefile    # dist/tr4mpass-<version>-windows-x64-onefile.exe
```

The single-file launcher unpacks the distribution next to itself on first
run (or into `%LOCALAPPDATA%\tr4mpass` when its own directory is read-only,
for example under `Program Files`), then starts `tr4mpass.exe`, forwarding
arguments, console output and the exit code. Later runs reuse the unpacked
files -- delete them to force a fresh unpack. When it is double-clicked (a
console it owns itself) it waits for Enter before closing, so the output
stays readable; started from a shell it returns immediately.

## 4a. Graphical front-end (`tr4mpass-gui.exe`)

`make gui` builds a small native Win32 window around the command-line tool
(it is also built by `make dist`). It needs no runtime beyond the DLLs already
in `dist/`.

- **Detect device** runs the tool with `-d` (detect only).
- **Start** runs the full pipeline; the mode radios map to the CLI flags
  (`Path A` = `-a`, `Path B` = `-b`, `Activate only` = `--activate-only`,
  `Probe Albert` = `--probe-albert`, `Auto` = no flag).
- **Verbose** / **Dry run** add `-v` / `-n`; the `CPID` and `ECID` boxes add
  `--cpid <hex>` / `--ecid <hex>`.
- **Stop** terminates a run; **Clear** empties the log.

The tool's output (stdout and stderr) is streamed into the log pane and the
exit code is shown in the status bar. The GUI looks for `tr4mpass.exe` beside
itself first, then in `dist\` -- keep it in the same folder as the tool and
its DLLs, otherwise it reports that the tool was not found.

## 4b. Guided launcher (`start.ps1`)

The POSIX tree ships `start.sh`, which refuses to run outside a Unix shell.
`start.ps1` is its native Windows counterpart and needs nothing but
PowerShell 5.1:

```powershell
.\start.ps1                     # detect, guide into DFU if needed, then run
.\start.ps1 -NoWait             # detect once and exit
.\start.ps1 -TimeoutSeconds 60  # shorter wait for a device
.\start.ps1 -ToolArgs '-v'      # forward arguments to tr4mpass.exe
```

It looks for `tr4mpass.exe` next to itself or in `dist\`, runs
`--detect-only`, prints DFU entry instructions for both Home-button and
Face ID devices when nothing is found, polls until a device appears (or the
timeout expires), then starts the tool. OS and dependency checks from the
shell version are unnecessary here -- the bundled folder already has
everything.

If script execution is blocked by policy, run it with
`powershell -ExecutionPolicy Bypass -File .\start.ps1`.

## 5. Version info and manifest

`res/tr4mpass.rc` is compiled by `windres` and linked into the executable, so
the exe carries:

- a **version resource** (file/product version taken from
  `TR4MPASS_VERSION` in `include/tr4mpass.h`, shown in the Explorer file
  properties dialog),
- an **application manifest** declaring Windows 7-11 compatibility,
  `longPathAware`, and `asInvoker` privileges (no UAC prompt).

## How the port works

The upstream sources are POSIX (they include `<sys/socket.h>`,
`<netinet/in.h>`, `<arpa/inet.h>`, `<poll.h>`, `<termios.h>`, ...). MinGW
provides WinSock but none of those headers, so the Windows build adds a small
compatibility layer:

| File | Purpose |
| --- | --- |
| `include/compat/win32_compat.h` | Force-included (`-include compat/win32_compat.h`). Pulls in `winsock2.h`/`ws2tcpip.h`/`io.h`, maps `read`/`write` to `_read`/`_write`, defines `TP_SOCKET_CLOSE()` (`closesocket`) and `TP_SOCKET_INIT()` (`WSAStartup`), and redirects `getenv`/`setenv`/`unsetenv` to the `tp_*` implementations. |
| `include/compat/win32/*.h` | Empty stub headers for the POSIX headers MinGW lacks. |
| `src/util/win32_compat.c` | `win32_socket_init()`, `tp_ansi_supported()`, plus `tp_getenv`/`tp_setenv`/`tp_unsetenv`. Windows cannot store an environment variable with an empty value (`SetEnvironmentVariable(name, "")` *deletes* it), while POSIX `setenv(name, "", 1)` keeps it defined-but-empty -- so an empty-value side table preserves the POSIX semantics the code and tests rely on. `tp_getenv` returns a pointer into the process environment block, so several looked-up values stay valid at once. |

Console colours go through `TP_ANSI_ISATTY(fd)`: `isatty()` alone is not
enough on Windows, because conhost only renders ANSI escapes once
`ENABLE_VIRTUAL_TERMINAL_PROCESSING` is enabled on the handle.

Sockets are closed through `TP_SOCKET_CLOSE()` because a WinSock `SOCKET`
must be released with `closesocket()`, not `close()`.

## The POSIX assumption this port had to fix

`getenv` pointers are valid until the next `setenv`/`putenv`. A shim that
returns a pointer into a private, reused cache buffer breaks that: callers
legitimately hold several environment pointers at once (bundle paths), and the
second lookup silently invalidates the first. `tp_getenv` therefore scans
`_environ` and returns a pointer into the environment block itself.

## Tests

```bash
make test         # unit tests
make test-mocks   # unit + mocked end-to-end tests
```

`test-mocks` needs the import-attribute overrides `IRECV_API=` and
`-DCURL_STATICLIB` (already in the Makefile's Windows block) so the mocks can
redefine symbols the import libraries declare as `dllimport`.

## Driver note (USB)

libusb on Windows needs a driver bound to the Apple USB device. For DFU mode
use [Zadig](https://zadig.akeo.ie/) to install the **WinUSB** driver on the
`Apple Mobile Device (DFU Mode)` interface. For normal mode, install iTunes
(or the Apple Mobile Device Support package) so the Apple USB driver is
present.

## Known limitations

- Checkm8 timing is tighter on Windows than on Linux/macOS. If the exploit
  fails intermittently, retry, and prefer a USB 2.0 port.
- A single statically linked exe is not possible with the MSYS2 libraries:
  `libplist-2.0.a`/`libusb-1.0.a` are built with `__declspec(dllimport)` and
  miss symbols. Ship the `dist/` folder (or the zip) instead.
