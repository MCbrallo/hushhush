#include "doctor.h"

#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define SEEN_CAP      1024
#define PROCESS_CAP   4096
#define LINEAGE_CAP   256
#define LINEAGE_DEPTH 4 /* the program and three generations above it */

/* A Windows Terminal window and the pseudo console of the program it hosts
 * appear within this span of each other, the pseudo console usually ~300 ms later. */
#define PAIRING_BEFORE_MS 500
#define PAIRING_AFTER_MS  2000

typedef enum {
    KIND_CONSOLE_HOST, /* classic console window, owned by the program itself */
    KIND_TERMINAL,     /* Windows Terminal window, owned by WindowsTerminal.exe */
    KIND_MINTTY,       /* Git Bash's own terminal */
    KIND_PSEUDO        /* invisible window of the program a terminal hosts */
} Kind;

typedef struct {
    HWND window;
    Kind kind;
    ULONGLONG shown;
    ULONGLONG hidden; /* 0 while still visible */
    int took_focus;
    int paired;
    wchar_t lineage[LINEAGE_CAP]; /* "program.exe < parent.exe < grandparent.exe" */
} Seen;

static Seen seen[SEEN_CAP];
static int seen_count, seen_dropped;
static DWORD main_thread;

static const struct {
    const wchar_t *class_name;
    Kind kind;
} watched_classes[] = {
    {L"ConsoleWindowClass", KIND_CONSOLE_HOST},
    {L"CASCADIA_HOSTING_WINDOW_CLASS", KIND_TERMINAL},
    {L"mintty", KIND_MINTTY},
    {L"PseudoConsoleWindow", KIND_PSEUDO},
};

/* Names the process and its ancestors, as they are at the moment the window
 * appears: the program may be gone a few milliseconds later. */
static void describe_lineage(DWORD pid, wchar_t *out)
{
    static PROCESSENTRY32W processes[PROCESS_CAP];
    PROCESSENTRY32W entry = {.dwSize = sizeof entry};
    int count = 0;

    out[0] = 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        for (BOOL more = Process32FirstW(snapshot, &entry); more && count < PROCESS_CAP;
             more = Process32NextW(snapshot, &entry))
            processes[count++] = entry;
        CloseHandle(snapshot);
    }

    for (int depth = 0; depth < LINEAGE_DEPTH && pid != 0; depth++) {
        const PROCESSENTRY32W *found = NULL;
        for (int i = 0; i < count && found == NULL; i++)
            if (processes[i].th32ProcessID == pid)
                found = &processes[i];
        if (found == NULL)
            break;
        size_t used = wcslen(out);
        swprintf(out + used, LINEAGE_CAP - used, depth == 0 ? L"%ls" : L" < %ls", found->szExeFile);
        if (found->th32ParentProcessID == pid)
            break;
        pid = found->th32ParentProcessID;
    }
    if (out[0] == 0)
        wcscpy(out, L"(process already gone)");
}

static Seen *find_visible(HWND window)
{
    for (int i = seen_count - 1; i >= 0; i--)
        if (seen[i].window == window && seen[i].hidden == 0)
            return &seen[i];
    return NULL;
}

static void record_shown(HWND window)
{
    wchar_t class_name[64];
    if (GetAncestor(window, GA_ROOT) != window || !GetClassNameW(window, class_name, 64))
        return;
    for (size_t i = 0; i < sizeof watched_classes / sizeof watched_classes[0]; i++) {
        if (wcscmp(class_name, watched_classes[i].class_name) != 0)
            continue;
        if (seen_count == SEEN_CAP) {
            seen_dropped++;
            return;
        }
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        Seen *s = &seen[seen_count++];
        memset(s, 0, sizeof *s);
        s->window = window;
        s->kind = watched_classes[i].kind;
        s->shown = GetTickCount64();
        describe_lineage(pid, s->lineage);
        return;
    }
}

static void CALLBACK on_window_event(HWINEVENTHOOK hook, DWORD event, HWND window, LONG object, LONG child,
                                     DWORD thread, DWORD time)
{
    (void)hook, (void)thread, (void)time;
    if (window == NULL || object != OBJID_WINDOW || child != CHILDID_SELF)
        return;
    Seen *s = event == EVENT_OBJECT_SHOW ? NULL : find_visible(window);
    switch (event) {
    case EVENT_OBJECT_SHOW:
        record_shown(window);
        break;
    case EVENT_OBJECT_HIDE:
    case EVENT_OBJECT_DESTROY:
        if (s)
            s->hidden = GetTickCount64();
        break;
    case EVENT_SYSTEM_FOREGROUND:
        if (s)
            s->took_focus = 1;
        break;
    }
}

static BOOL WINAPI on_ctrl_c(DWORD signal)
{
    (void)signal;
    PostThreadMessageW(main_thread, WM_QUIT, 0, 0);
    return TRUE;
}

/* A Windows Terminal window is owned by WindowsTerminal.exe. The program it
 * hosts owns an invisible pseudo console window created at about the same
 * time, so the program's lineage is taken from there. */
static const wchar_t *program_lineage(Seen *s)
{
    if (s->kind != KIND_TERMINAL)
        return s->lineage;
    for (int i = 0; i < seen_count; i++) {
        Seen *p = &seen[i];
        if (p->kind == KIND_PSEUDO && !p->paired && p->shown + PAIRING_BEFORE_MS >= s->shown &&
            p->shown <= s->shown + PAIRING_AFTER_MS) {
            p->paired = 1;
            return p->lineage;
        }
    }
    return L"(program not identified)";
}

typedef struct {
    const wchar_t *lineage;
    Kind kind;
    int count, still_open, focus;
    ULONGLONG visible_total;
} Group;

static int by_count(const void *a, const void *b)
{
    return ((const Group *)b)->count - ((const Group *)a)->count;
}

static void print_report(ULONGLONG watched_ms)
{
    static Group groups[SEEN_CAP];
    int group_count = 0, windows = 0;

    for (int i = 0; i < seen_count; i++) {
        Seen *s = &seen[i];
        if (s->kind == KIND_PSEUDO)
            continue;
        const wchar_t *lineage = program_lineage(s);
        Group *g = NULL;
        for (int j = 0; j < group_count; j++)
            if (groups[j].kind == s->kind && wcscmp(groups[j].lineage, lineage) == 0)
                g = &groups[j];
        if (g == NULL) {
            g = &groups[group_count++];
            memset(g, 0, sizeof *g);
            g->lineage = lineage;
            g->kind = s->kind;
        }
        g->count++;
        g->focus += s->took_focus;
        if (s->hidden)
            g->visible_total += s->hidden - s->shown;
        else
            g->still_open++;
        windows++;
    }

    unsigned seconds = (unsigned)((watched_ms + 500) / 1000);
    if (windows == 0) {
        wprintf(L"No console window appeared in %u s.\n", seconds);
        return;
    }
    wprintf(L"%d console window%ls appeared in %u s.\n", windows, windows == 1 ? L"" : L"s", seconds);
    qsort(groups, (size_t)group_count, sizeof groups[0], by_count);
    for (int i = 0; i < group_count; i++) {
        const Group *g = &groups[i];
        static const wchar_t *host[] = {L"console host", L"Windows Terminal", L"mintty", L""};
        wprintf(L"\n  %d x %ls\n      %ls", g->count, g->lineage, host[g->kind]);
        int closed = g->count - g->still_open;
        if (closed > 0)
            wprintf(L", visible %llu ms on average", g->visible_total / (ULONGLONG)closed);
        if (g->still_open > 0)
            wprintf(L", %d still open", g->still_open);
        if (g->focus > 0)
            wprintf(L", took the focus %d time%ls", g->focus, g->focus == 1 ? L"" : L"s");
        wprintf(L"\n");
        if (wcsstr(g->lineage, L"WmiPrvSE.exe"))
            wprintf(L"      started through WMI, which no agent setting can reach\n");
    }
    if (seen_dropped > 0)
        wprintf(L"\n%d more windows were not recorded.\n", seen_dropped);
}

int doctor(unsigned seconds)
{
    main_thread = GetCurrentThreadId();
    HWINEVENTHOOK window_hook = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE, NULL, on_window_event, 0, 0,
                                                WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    HWINEVENTHOOK focus_hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL, on_window_event,
                                               0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (window_hook == NULL || focus_hook == NULL) {
        fwprintf(stderr, L"cannot watch the desktop (error %lu)\n", GetLastError());
        return 1;
    }
    SetConsoleCtrlHandler(on_ctrl_c, TRUE);
    wprintf(L"Watching for console windows for %u s. Use your agents as usual. Press Ctrl+C to stop early.\n\n",
            seconds);
    fflush(stdout);

    ULONGLONG started = GetTickCount64();
    SetTimer(NULL, 0, seconds * 1000, NULL);
    MSG message;
    while (GetMessageW(&message, NULL, 0, 0) > 0 && message.message != WM_TIMER)
        DispatchMessageW(&message);

    UnhookWinEvent(window_hook);
    UnhookWinEvent(focus_hook);
    print_report(GetTickCount64() - started);
    return 0;
}
