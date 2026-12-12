/*
 * win32_compat.c -- WinSock startup for the native Windows build.
 *
 * Socket-using modules call win32_socket_init() before their first
 * socket(); repeated calls are cheap and only the first one performs
 * WSAStartup().  WSACleanup() is intentionally never called: the
 * process keeps its sockets until exit, and calling cleanup while
 * another thread still owns a socket would break it.
 */

#ifdef _WIN32

#define TP_WIN32_COMPAT_IMPL
#include "compat/win32_compat.h"

int
win32_socket_init(void)
{
    static int initialized;
    WSADATA wsa;

    if (initialized)
        return 0;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return -1;
    initialized = 1;
    return 0;
}

/*
 * Console colour.
 *
 * MinGW's headers may predate ENABLE_VIRTUAL_TERMINAL_PROCESSING; the
 * flag value is fixed by the console API (wincon.h) and safe to define.
 */
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

int
tp_ansi_supported(int fd)
{
    DWORD mode;
    intptr_t handle;

    if (!_isatty(fd))
        return 0;
    handle = _get_osfhandle(fd);
    if (handle == -1)
        return 0;
    if (!GetConsoleMode((HANDLE)handle, &mode))
        return 0;
    if (!(mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
        mode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING;
        if (!SetConsoleMode((HANDLE)handle, mode))
            return 0;
    }
    return 1;
}

/*
 * Empty-valued environment variables.
 *
 * Windows deletes a variable when it is set to "", but POSIX keeps it
 * defined and empty, and callers rely on the difference (env_get
 * returns "" instead of the default).  Empty values therefore live in
 * this side table, and tp_getenv() checks it first.  The table only
 * ever holds a handful of TR4MPASS_* test/config names.
 */
#define TP_EMPTY_ENV_MAX 32

static const char *g_empty_env[TP_EMPTY_ENV_MAX];

static int
empty_env_find(const char *name)
{
    int i;

    for (i = 0; i < TP_EMPTY_ENV_MAX; ++i)
        if (g_empty_env[i] && strcmp(g_empty_env[i], name) == 0)
            return i;
    return -1;
}

static int
empty_env_add(const char *name)
{
    int i;

    if (empty_env_find(name) >= 0)
        return 0;
    for (i = 0; i < TP_EMPTY_ENV_MAX; ++i) {
        if (!g_empty_env[i]) {
            g_empty_env[i] = _strdup(name);
            return g_empty_env[i] ? 0 : -1;
        }
    }
    return -1;
}

static void
empty_env_remove(const char *name)
{
    int i = empty_env_find(name);

    if (i < 0)
        return;
    free((void *)g_empty_env[i]);
    g_empty_env[i] = NULL;
}

const char *
tp_getenv(const char *name)
{
    char **entry;
    size_t len;

    if (!name || !*name)
        return NULL;
    if (empty_env_find(name) >= 0)
        return "";
    /*
     * Return a pointer into the CRT's environment block, like POSIX
     * getenv(): it stays valid until the next setenv/putenv, and
     * callers may hold several of them at once.  (A private cache
     * buffer would dangle as soon as the next lookup overwrote it.)
     */
    len = strlen(name);
    for (entry = _environ; entry && *entry; ++entry) {
        if (strncmp(*entry, name, len) == 0 && (*entry)[len] == '=')
            return *entry + len + 1;
    }
    return NULL;
}

int
tp_setenv(const char *name, const char *value, int overwrite)
{
    if (!name || !*name || strchr(name, '='))
        return -1;
    if (!overwrite && tp_getenv(name))
        return 0;
    if (value && value[0] != '\0') {
        empty_env_remove(name);
        return _putenv_s(name, value);
    }
    /* Setting "" must leave the name defined with an empty value. */
    if (_putenv_s(name, " ") != 0)
        return -1;
    return empty_env_add(name);
}

int
tp_unsetenv(const char *name)
{
    if (!name || !*name)
        return -1;
    empty_env_remove(name);
    return _putenv_s(name, "");
}

#endif /* _WIN32 */
