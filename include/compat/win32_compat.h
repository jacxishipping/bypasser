#ifndef TP_WIN32_COMPAT_H
#define TP_WIN32_COMPAT_H

/*
 * win32_compat.h -- native Windows (MinGW-w64) shims for the POSIX
 * APIs tr4mpass relies on.
 *
 * The project was written for Linux/macOS, where BSD sockets, setenv()
 * and read()/write() on descriptors are part of the platform.  On
 * Windows the socket stack is WinSock and descriptor I/O lives in
 * <io.h>, so this header maps the POSIX names onto their Windows
 * equivalents.  It is force-included by the Makefile when the target
 * is Windows, which keeps every source file free of #ifdef clutter.
 *
 * It is force-included (gcc -include), so it must not depend on
 * anything but the CRT headers.
 */

#ifndef _WIN32
#error "win32_compat.h is only for Windows builds"
#endif

/* Pull in WinSock before windows.h anywhere in the same TU. */
#include <winsock2.h>
#include <ws2tcpip.h>

#include <direct.h>
#include <io.h>
#include <process.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

/*
 * POSIX socket headers are absent from MinGW-w64.  The WinSock headers
 * above provide sockaddr_in, htons(), inet_pton() and friends, so the
 * project's <sys/socket.h>, <netinet/in.h> and <arpa/inet.h> includes
 * are satisfied by empty stand-ins here (see the header search path set
 * up by the Makefile: compat/win32/include).
 */

#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif

/* Descriptor I/O: <io.h> spells them with a leading underscore. */
#ifndef read
#define read  _read
#endif
#ifndef write
#define write _write
#endif

/* BSD sockets use int descriptors, WinSock SOCKETs close via closesocket(). */
#ifndef TP_SOCKET_CLOSE
#define TP_SOCKET_CLOSE(s) closesocket((SOCKET)(s))
#endif

/*
 * MinGW has no setenv()/unsetenv(), and Windows cannot even store an
 * environment variable whose value is empty: _putenv_s(name, "") and
 * SetEnvironmentVariable(name, "") both delete it, whereas POSIX keeps
 * it defined-but-empty (env_get distinguishes "unset" from "empty").
 * The shim in win32_compat.c tracks empty values in a side table and
 * answers getenv() from it, so the POSIX behaviour is preserved.
 */
const char *tp_getenv(const char *name);
int tp_setenv(const char *name, const char *value, int overwrite);
int tp_unsetenv(const char *name);

/* win32_compat.c implements these; it must keep the real CRT names. */
#ifndef TP_WIN32_COMPAT_IMPL
#ifndef getenv
#define getenv   tp_getenv
#endif
#ifndef setenv
#define setenv   tp_setenv
#endif
#ifndef unsetenv
#define unsetenv tp_unsetenv
#endif
#endif

/*
 * One-time WinSock initialization.  Callers that open sockets call
 * win32_socket_init() first; it is idempotent and thread-safe enough
 * for our use (WSACleanup is deliberately never called so the process
 * can keep sockets open until exit).
 */
int win32_socket_init(void);

/*
 * ANSI colour support.  A Windows console only renders the ESC[..m
 * sequences log.c emits after ENABLE_VIRTUAL_TERMINAL_PROCESSING is
 * turned on for the handle; otherwise the user sees raw escape text.
 * Returns non-zero only when fd is a terminal that will render colour
 * (the mode is enabled as a side effect).
 */
int tp_ansi_supported(int fd);

/* log.c checks this instead of isatty() so Windows gets the VT setup. */
#ifndef TP_ANSI_ISATTY
#define TP_ANSI_ISATTY(fd) tp_ansi_supported(fd)
#endif

#endif /* TP_WIN32_COMPAT_H */
