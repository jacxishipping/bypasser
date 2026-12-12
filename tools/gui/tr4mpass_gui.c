/*
 * tr4mpass_gui.c -- native Win32 front-end for tr4mpass.exe
 *
 * Runs the command-line tool in a hidden console with redirected output and
 * streams it into the window, so no terminal flashes up.  The tool is looked
 * up next to this executable, or in dist\ / ..\dist\ when run from the source
 * tree.  Build with `make gui`.
 */

#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#define _WIN32_IE 0x0600
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TP_TITLE "tr4mpass"

/* Control ids */
#define IDC_DETECT   100
#define IDC_START    101
#define IDC_STOP     102
#define IDC_CLEAR    103
#define IDC_OUTPUT   104
#define IDC_STATUS   105
#define IDC_TOOLPATH 106
#define IDC_VERBOSE  110
#define IDC_DRYRUN   111
#define IDC_CPID     112
#define IDC_ECID     113
#define IDC_MODE_AUTO   120
#define IDC_MODE_A      121
#define IDC_MODE_B      122
#define IDC_MODE_ACT    123
#define IDC_MODE_PROBE  124

/* Worker thread -> UI thread messages */
#define WM_APP_LINE (WM_APP + 1)
#define WM_APP_DONE (WM_APP + 2)

#define OUTPUT_LIMIT 2000000

static HWND g_hwnd;
static HWND g_output;
static HWND g_status;
static HWND g_start;
static HWND g_stop;
static HWND g_detect;
static HFONT g_font_out;

static PVOID g_proc;             /* running child process, for Stop */
static volatile LONG g_running;
static char g_tool[MAX_PATH];    /* resolved tr4mpass.exe */
static char g_workdir[MAX_PATH];

struct Job {
    HWND hwnd;
    HANDLE read_end;
    HANDLE proc;
};

/* ---------------------------------------------------------------- */
/* Helpers                                                          */
/* ---------------------------------------------------------------- */

static int file_exists(const char *path)
{
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

/* Joins dir + "\\" + name into out; 0 on overflow. */
static int join_path(char *out, size_t cap, const char *dir, const char *name)
{
    size_t d = strlen(dir), n = strlen(name);
    int sep = d > 0 && dir[d - 1] != '\\';
    if (d + n + (size_t)sep + 1 > cap)
        return 0;
    memcpy(out, dir, d);
    if (sep)
        out[d++] = '\\';
    memcpy(out + d, name, n + 1);
    return 1;
}

static void path_dir(char *path)
{
    char *slash = strrchr(path, '\\');
    if (slash)
        *slash = '\0';
}

static void message(const char *text, UINT flags)
{
    MessageBoxA(g_hwnd, text, TP_TITLE, flags);
}

static void set_status(const char *text)
{
    SetWindowTextA(g_status, text);
}

static HWND make_control(const char *cls, const char *text, DWORD style,
                         int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExA(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                            x, y, w, h, g_hwnd, (HMENU)(INT_PTR)id,
                            GetModuleHandleA(NULL), NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    return c;
}

/* Appends one line to the read-only output box and scrolls to it. */
static void append_line(HWND edit, const char *text)
{
    int len = GetWindowTextLengthA(edit);
    if (len > OUTPUT_LIMIT) {
        SetWindowTextA(edit, "");
        len = 0;
    }
    SendMessageA(edit, EM_SETSEL, len, len);
    SendMessageA(edit, EM_REPLACESEL, FALSE, (LPARAM)text);
    SendMessageA(edit, EM_REPLACESEL, FALSE, (LPARAM)"\r\n");
    SendMessageA(edit, EM_SCROLLCARET, 0, 0);
}

/* A tr4mpass.exe is only usable when its runtime DLLs sit next to it;
 * without them Windows shows a loader error and the process hangs. */
static int tool_runnable(const char *dir)
{
    static const char *needed[] = {
        "libimobiledevice-1.0.dll",
        "libirecovery-1.0.dll",
        "libplist-2.0.dll",
    };
    char dll[MAX_PATH];
    for (size_t i = 0; i < sizeof needed / sizeof needed[0]; i++) {
        if (!join_path(dll, sizeof dll, dir, needed[i]))
            return 0;
        if (!file_exists(dll))
            return 0;
    }
    return 1;
}

/* Locates tr4mpass.exe: beside the GUI, then dist\ and ..\dist\. */
static int find_tool(void)
{
    char self[MAX_PATH];
    if (!GetModuleFileNameA(NULL, self, sizeof self))
        return 0;
    path_dir(self);

    static const char *candidates[] = { "", "dist", "..\\dist", ".." };
    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) {
        char dir[MAX_PATH];
        char exe[MAX_PATH];
        if (candidates[i][0]) {
            if (!join_path(dir, sizeof dir, self, candidates[i]))
                continue;
        } else {
            snprintf(dir, sizeof dir, "%s", self);
        }
        if (!join_path(exe, sizeof exe, dir, "tr4mpass.exe"))
            continue;
        if (!file_exists(exe) || !tool_runnable(dir))
            continue;
        snprintf(g_tool, sizeof g_tool, "%s", exe);
        snprintf(g_workdir, sizeof g_workdir, "%s", dir);
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- */
/* Child process runner                                             */
/* ---------------------------------------------------------------- */

static void post_line(HWND hwnd, const char *line)
{
    size_t len = strlen(line) + 1;
    char *copy = malloc(len);
    if (!copy)
        return;
    memcpy(copy, line, len);
    if (!PostMessageA(hwnd, WM_APP_LINE, 0, (LPARAM)copy))
        free(copy);
}

static DWORD WINAPI run_thread(LPVOID param)
{
    struct Job *job = param;
    HWND hwnd = job->hwnd;
    char buf[4096];
    char line[8192];
    size_t used = 0;
    DWORD got = 0;

    while (ReadFile(job->read_end, buf, sizeof buf, &got, NULL) && got > 0) {
        for (DWORD i = 0; i < got; i++) {
            char c = buf[i];
            if (c == '\n') {
                if (used && line[used - 1] == '\r')
                    used--;
                line[used] = '\0';
                post_line(hwnd, line);
                used = 0;
            } else if (used + 1 < sizeof line) {
                line[used++] = c;
            }
        }
    }
    if (used) {
        line[used] = '\0';
        post_line(hwnd, line);
    }

    WaitForSingleObject(job->proc, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(job->proc, &code);
    CloseHandle(job->read_end);
    free(job);
    PostMessageA(hwnd, WM_APP_DONE, (WPARAM)code, (LPARAM)0);
    return 0;
}

static void set_running_ui(int running)
{
    EnableWindow(g_start, !running);
    EnableWindow(g_detect, !running);
    EnableWindow(g_stop, running);
}

static void start_run(const char *extra)
{
    if (InterlockedCompareExchange(&g_running, 1, 0) != 0)
        return;
    if (!g_tool[0]) {
        message("tr4mpass.exe was not found next to this program or in dist\\.\n"
                "Keep the GUI in the same folder as the tool.", MB_ICONERROR);
        InterlockedExchange(&g_running, 0);
        return;
    }

    char cmd[8192];
    int n = snprintf(cmd, sizeof cmd, "\"%s\"", g_tool);

    static const struct { int id; const char *flag; } modes[] = {
        { IDC_MODE_A, "-a" },
        { IDC_MODE_B, "-b" },
        { IDC_MODE_ACT, "--activate-only" },
        { IDC_MODE_PROBE, "--probe-albert" },
    };
    for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++)
        if (IsDlgButtonChecked(g_hwnd, modes[i].id))
            n += snprintf(cmd + n, sizeof cmd - n, " %s", modes[i].flag);

    if (IsDlgButtonChecked(g_hwnd, IDC_VERBOSE))
        n += snprintf(cmd + n, sizeof cmd - n, " -v");
    if (IsDlgButtonChecked(g_hwnd, IDC_DRYRUN))
        n += snprintf(cmd + n, sizeof cmd - n, " -n");
    if (extra)
        n += snprintf(cmd + n, sizeof cmd - n, " %s", extra);

    static const struct { int id; const char *flag; } values[] = {
        { IDC_CPID, "--cpid" },
        { IDC_ECID, "--ecid" },
    };
    for (size_t i = 0; i < sizeof values / sizeof values[0]; i++) {
        char value[64];
        GetWindowTextA(GetDlgItem(g_hwnd, values[i].id), value, sizeof value);
        if (value[0])
            n += snprintf(cmd + n, sizeof cmd - n, " %s %s", values[i].flag, value);
    }

    append_line(g_output, cmd);
    set_status("Running...");
    set_running_ui(1);

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof sa;
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        append_line(g_output, "error: could not create a pipe");
        set_status("Idle");
        set_running_ui(0);
        InterlockedExchange(&g_running, 0);
        return;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    HANDLE nul = CreateFileA("NUL", GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             OPEN_EXISTING, 0, NULL);

    STARTUPINFOA si;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nul;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof pi);
    char *mutable_cmd = _strdup(cmd);
    BOOL ok = mutable_cmd &&
              CreateProcessA(NULL, mutable_cmd, NULL, NULL, TRUE,
                             CREATE_NO_WINDOW, NULL, g_workdir, &si, &pi);
    free(mutable_cmd);
    CloseHandle(wr);
    if (nul)
        CloseHandle(nul);

    if (!ok) {
        char msg[128];
        snprintf(msg, sizeof msg, "error: could not start tr4mpass.exe (error %lu)",
                 (unsigned long)GetLastError());
        append_line(g_output, msg);
        CloseHandle(rd);
        set_status("Idle");
        set_running_ui(0);
        InterlockedExchange(&g_running, 0);
        return;
    }
    CloseHandle(pi.hThread);
    InterlockedExchangePointer(&g_proc, pi.hProcess);

    struct Job *job = malloc(sizeof *job);
    HANDLE thread = NULL;
    if (job) {
        job->hwnd = g_hwnd;
        job->read_end = rd;
        job->proc = pi.hProcess;
        thread = CreateThread(NULL, 0, run_thread, job, 0, NULL);
    }
    if (!thread) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(rd);
        InterlockedExchangePointer(&g_proc, NULL);
        set_running_ui(0);
        InterlockedExchange(&g_running, 0);
        free(job);
        return;
    }
    CloseHandle(thread);
}

static void stop_run(void)
{
    HANDLE proc = InterlockedCompareExchangePointer(&g_proc, NULL, NULL);
    if (proc) {
        TerminateProcess(proc, 1);
        set_status("Stopping...");
    }
}

/* ---------------------------------------------------------------- */
/* Window                                                           */
/* ---------------------------------------------------------------- */

static void layout(int w, int h)
{
    const int margin = 10;
    int inner = w - 2 * margin;

    MoveWindow(g_detect, margin, margin, 110, 26, TRUE);
    MoveWindow(GetDlgItem(g_hwnd, IDC_TOOLPATH), margin + 120, margin + 5,
               inner - 120, 18, TRUE);

    MoveWindow(GetDlgItem(g_hwnd, IDC_MODE_AUTO), margin + 14, 60, 60, 20, TRUE);
    MoveWindow(GetDlgItem(g_hwnd, IDC_MODE_A), margin + 80, 60, 60, 20, TRUE);
    MoveWindow(GetDlgItem(g_hwnd, IDC_MODE_B), margin + 146, 60, 60, 20, TRUE);
    MoveWindow(GetDlgItem(g_hwnd, IDC_MODE_ACT), margin + 212, 60, 100, 20, TRUE);
    MoveWindow(GetDlgItem(g_hwnd, IDC_MODE_PROBE), margin + 318, 60, 110, 20, TRUE);

    MoveWindow(GetDlgItem(g_hwnd, IDC_VERBOSE), margin + 14, 88, 80, 20, TRUE);
    MoveWindow(GetDlgItem(g_hwnd, IDC_DRYRUN), margin + 100, 88, 80, 20, TRUE);
    MoveWindow(GetDlgItem(g_hwnd, IDC_CPID), margin + 216, 88, 90, 22, TRUE);
    MoveWindow(GetDlgItem(g_hwnd, IDC_ECID), margin + 396, 88, 110, 22, TRUE);

    MoveWindow(g_start, margin, 126, 90, 28, TRUE);
    MoveWindow(g_stop, margin + 100, 126, 90, 28, TRUE);
    MoveWindow(GetDlgItem(g_hwnd, IDC_CLEAR), margin + 200, 126, 90, 28, TRUE);

    MoveWindow(g_output, margin, 164, inner, h - 164 - 32, TRUE);
    MoveWindow(g_status, margin, h - 24, inner, 18, TRUE);
}

static void create_controls(void)
{
    g_detect = make_control("BUTTON", "Detect device", BS_PUSHBUTTON,
                            0, 0, 0, 0, IDC_DETECT);
    make_control("STATIC", "", SS_PATHELLIPSIS, 0, 0, 0, 0, IDC_TOOLPATH);

    make_control("BUTTON", "Mode", BS_GROUPBOX, 10, 44, 780, 74, -1);

    HWND first = make_control("BUTTON", "Auto", BS_AUTORADIOBUTTON | WS_GROUP,
                              0, 0, 0, 0, IDC_MODE_AUTO);
    SendMessageA(first, BM_SETCHECK, BST_CHECKED, 0);
    make_control("BUTTON", "Path A", BS_AUTORADIOBUTTON, 0, 0, 0, 0, IDC_MODE_A);
    make_control("BUTTON", "Path B", BS_AUTORADIOBUTTON, 0, 0, 0, 0, IDC_MODE_B);
    make_control("BUTTON", "Activate only", BS_AUTORADIOBUTTON, 0, 0, 0, 0, IDC_MODE_ACT);
    make_control("BUTTON", "Probe Albert", BS_AUTORADIOBUTTON, 0, 0, 0, 0, IDC_MODE_PROBE);

    make_control("BUTTON", "Verbose", BS_AUTOCHECKBOX, 0, 0, 0, 0, IDC_VERBOSE);
    make_control("BUTTON", "Dry run", BS_AUTOCHECKBOX, 0, 0, 0, 0, IDC_DRYRUN);
    HWND cpid = make_control("EDIT", "", WS_BORDER | ES_AUTOHSCROLL,
                             0, 0, 0, 0, IDC_CPID);
    SendMessageA(cpid, EM_SETCUEBANNER, TRUE, (LPARAM)L"CPID (hex)");
    HWND ecid = make_control("EDIT", "", WS_BORDER | ES_AUTOHSCROLL,
                             0, 0, 0, 0, IDC_ECID);
    SendMessageA(ecid, EM_SETCUEBANNER, TRUE, (LPARAM)L"ECID (hex)");

    g_start = make_control("BUTTON", "Start", BS_DEFPUSHBUTTON | WS_DISABLED,
                           0, 0, 0, 0, IDC_START);
    g_stop = make_control("BUTTON", "Stop", BS_PUSHBUTTON | WS_DISABLED,
                          0, 0, 0, 0, IDC_STOP);
    make_control("BUTTON", "Clear", BS_PUSHBUTTON, 0, 0, 0, 0, IDC_CLEAR);

    g_output = make_control("EDIT", "",
                            WS_BORDER | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE |
                            ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
                            0, 0, 0, 0, IDC_OUTPUT);
    g_font_out = CreateFontA(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                            FIXED_PITCH | FF_MODERN, "Consolas");
    SendMessageA(g_output, WM_SETFONT, (WPARAM)g_font_out, TRUE);

    g_status = make_control("STATIC", "Idle", SS_LEFT, 0, 0, 0, 0, IDC_STATUS);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        g_hwnd = hwnd;
        create_controls();
        return 0;

    case WM_SIZE:
        layout(LOWORD(lp), HIWORD(lp));
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_DETECT:
            start_run("-d");
            return 0;
        case IDC_START:
            start_run(NULL);
            return 0;
        case IDC_STOP:
            stop_run();
            return 0;
        case IDC_CLEAR:
            SetWindowTextA(g_output, "");
            return 0;
        }
        return 0;

    case WM_APP_LINE: {
        char *line = (char *)lp;
        append_line(g_output, line);
        free(line);
        return 0;
    }

    case WM_APP_DONE: {
        HANDLE proc = InterlockedExchangePointer(&g_proc, NULL);
        if (proc)
            CloseHandle(proc);
        char text[160];
        if ((DWORD)wp == 0xC0000135u || (DWORD)wp == 0xC0000139u)
            snprintf(text, sizeof text,
                     "Finished (exit code 0x%08X: missing DLLs next to tr4mpass.exe)",
                     (unsigned)wp);
        else
            snprintf(text, sizeof text, "Finished (exit code %d)", (int)wp);
        append_line(g_output, text);
        set_status(text);
        InterlockedExchange(&g_running, 0);
        set_running_ui(0);
        return 0;
    }

    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        mm->ptMinTrackSize.x = 640;
        mm->ptMinTrackSize.y = 420;
        return 0;
    }

    case WM_CLOSE:
        if (InterlockedCompareExchange(&g_running, 0, 0))
            stop_run();
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (g_font_out)
            DeleteObject(g_font_out);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    (void)prev;
    (void)cmdline;

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof icc;
    icc.dwICC = ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    WNDCLASSA wc;
    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = "tr4mpass_gui";
    if (!RegisterClassA(&wc))
        return 1;

    HWND hwnd = CreateWindowExA(0, "tr4mpass_gui", TP_TITLE " GUI",
                               WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                               820, 560, NULL, NULL, inst, NULL);
    if (!hwnd)
        return 1;

    if (!find_tool()) {
        SetWindowTextA(GetDlgItem(hwnd, IDC_TOOLPATH),
                       "tr4mpass.exe not found -- keep this program in the dist folder");
    } else {
        SetWindowTextA(GetDlgItem(hwnd, IDC_TOOLPATH), g_tool);
        EnableWindow(g_start, TRUE);
    }

    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return (int)msg.wParam;
}
