/*
 * Tests for hush.exe. Run on Windows, from a terminal or from a script:
 *
 *     envelope_test.exe zig-out\bin\hush.exe
 *
 * One executable plays three roles, chosen by its first argument:
 *
 *   <path to hush.exe>    runner: prepares a sandbox folder, checks attached
 *                         mode itself, then starts the detached role
 *   detached <folder>     checks hidden mode from a process with no console,
 *                         which is the situation of a desktop agent
 *   probe <action> ...    the target program that the envelope starts
 *
 * In the sandbox, hush.exe is hard-linked as probe.exe and targets.txt points
 * probe.exe at this executable. Exit code 0 means every check passed.
 */

#include "support.h"

#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ---------------------------------------------------------------- probe */

/* probe report <code> [args]  prints console state and arguments, exits <code>
 * probe echo                  copies stdin to stdout, writes "err" to stderr
 * probe length ...            prints the length of its command line
 * probe sleep                 prints its process id and sleeps for a minute */
static int probe(int argc, wchar_t **argv)
{
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    if (argc >= 3 && wcscmp(argv[2], L"report") == 0) {
        HWND console = GetConsoleWindow();
        DWORD members[64];
        DWORD count = GetConsoleProcessList(members, 64);

        printf("console=%s\n", console == NULL ? "none" : (IsWindowVisible(console) ? "visible" : "hidden"));
        printf("console_processes=");
        for (DWORD i = 0; i < count && i < 64; i++)
            printf(" %lu", members[i]);
        printf(" \n");
        for (int i = 4; i < argc; i++) {
            char utf8[512];
            WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, utf8, sizeof utf8, NULL, NULL);
            printf("arg=[%s]\n", utf8);
        }
        fflush(stdout);
        return argc >= 4 ? (int)wcstoul(argv[3], NULL, 10) : 0;
    }
    if (argc >= 3 && wcscmp(argv[2], L"echo") == 0) {
        char buffer[4096];
        size_t n;
        while ((n = fread(buffer, 1, sizeof buffer, stdin)) > 0)
            fwrite(buffer, 1, n, stdout);
        fputs("err", stderr);
        return 0;
    }
    if (argc >= 3 && wcscmp(argv[2], L"length") == 0) {
        printf("length=%d\n", lstrlenW(GetCommandLineW()));
        return 0;
    }
    if (argc >= 3 && wcscmp(argv[2], L"sleep") == 0) {
        printf("pid=%lu\n", GetCurrentProcessId());
        fflush(stdout);
        Sleep(60000);
        return 0;
    }
    return 2;
}

/* --------------------------------------------------------------- helpers */

typedef struct {
    wchar_t probe_exe[MAX_PATH];
    wchar_t targets[MAX_PATH];
    wchar_t counts[MAX_PATH];
    wchar_t count_file[MAX_PATH];
} Sandbox;

static void sandbox_paths(Sandbox *s, const wchar_t *dir)
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    swprintf(s->probe_exe, MAX_PATH, L"%ls\\probe.exe", dir);
    swprintf(s->targets, MAX_PATH, L"%ls\\targets.txt", dir);
    swprintf(s->counts, MAX_PATH, L"%ls\\hushhush\\counts", dir);
    swprintf(s->count_file, MAX_PATH, L"%ls\\%04u-%02u-%02u.test", s->counts, now.wYear, now.wMonth, now.wDay);

    /* Counts go to the sandbox so the test leaves nothing behind. */
    SetEnvironmentVariableW(L"LOCALAPPDATA", dir);
    SetEnvironmentVariableW(L"HUSHHUSH_AGENT", L"test");
}

static void write_targets(const Sandbox *s, const wchar_t *probe_target)
{
    char utf8[MAX_PATH * 3];
    FILE *f = _wfopen(s->targets, L"wb");

    WideCharToMultiByte(CP_UTF8, 0, probe_target, -1, utf8, sizeof utf8, NULL, NULL);
    fprintf(f, "other.exe=C:\\nowhere\\other.exe\r\nprobe.exe=%s\r\n", utf8);
    fclose(f);
}

/* " <pid> ", as the probe lists the processes that share its console. */
static void own_pid_marker(char *marker, size_t cap)
{
    snprintf(marker, cap, " %lu ", GetCurrentProcessId());
}

/* Starts the probe through the envelope so that the command line the target
 * receives, with the target's path in front, is `length` characters long. */
static void launch_rebuilt_length(const Sandbox *s, const wchar_t *target, int length, Result *r)
{
    static wchar_t command[32767];
    const wchar_t *head = L" probe length ";
    int padding = length - ((int)wcslen(target) + 2) - (int)wcslen(head);

    int n = swprintf(command, 32767, L"\"%ls\"%ls", s->probe_exe, head);
    for (int i = 0; i < padding; i++)
        command[n + i] = L'x';
    command[n + padding] = 0;
    launch(command, 0, NULL, r, NULL);
}

/* Runs in the runner while it sends Ctrl+C to its own console, so that only
 * the probe reacts. It stays installed for the rest of the run. */
static BOOL WINAPI runner_ignores_ctrl_c(DWORD signal)
{
    (void)signal;
    return TRUE;
}

/* A program started through the envelope from a terminal must still stop on
 * Ctrl+C, as it would if started directly. */
static int ctrl_c_reaches_program(const Sandbox *s)
{
    wchar_t command[2048];
    Result r;
    PROCESS_INFORMATION envelope;
    DWORD code = 0;

    swprintf(command, 2048, L"\"%ls\" probe sleep", s->probe_exe);
    if (!launch(command, 0, NULL, &r, &envelope))
        return 0;
    SetConsoleCtrlHandler(runner_ignores_ctrl_c, TRUE);
    GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0);
    int ended = WaitForSingleObject(envelope.hProcess, 5000) == WAIT_OBJECT_0;
    if (!ended)
        TerminateProcess(envelope.hProcess, 1);
    GetExitCodeProcess(envelope.hProcess, &code);
    CloseHandle(envelope.hProcess);
    CloseHandle(envelope.hThread);
    return ended && code == (DWORD)STATUS_CONTROL_C_EXIT;
}

/* -------------------------------------------------------- detached role */

static int detached_checks(const wchar_t *dir)
{
    Sandbox s;
    Result r;
    wchar_t command[2048], self[MAX_PATH], path[MAX_PATH];
    char own[32];

    sandbox_paths(&s, dir);
    GetModuleFileNameW(NULL, self, MAX_PATH);
    own_pid_marker(own, sizeof own);

    swprintf(command, 2048,
             L"\"%ls\" probe report 7 plain \"two words\" \"quote\\\"inside\" back\\slash \"\" \u00f1and\u00fa \u65e5\u672c",
             s.probe_exe);
    launch(command, 0, NULL, &r, NULL);
    check(strstr(r.out, "console=none") != NULL && strstr(r.out, own) == NULL,
          "hidden mode gives the program its own console, without a window");
    check(r.exit_code == 7, "exit code passes through");
    check(strstr(r.out, "arg=[plain]\narg=[two words]\narg=[quote\"inside]\narg=[back\\slash]\narg=[]\n"
                        "arg=[\xc3\xb1" "and\xc3\xba]\narg=[\xe6\x97\xa5\xe6\x9c\xac]\n") != NULL,
          "arguments with spaces, quotes, backslashes, empty strings and Unicode arrive unchanged");
    check(file_size(s.count_file) == 1, "a hidden launch is counted once");

    swprintf(command, 2048, L"\"%ls\" probe echo", s.probe_exe);
    launch(command, 0, "line one\r\nline two\n", &r, NULL);
    check(strcmp(r.out, "line one\r\nline two\n") == 0 && strcmp(r.err, "err") == 0,
          "stdin, stdout and stderr pass through");

    swprintf(command, 2048, L"\"%ls\" probe report 3221225477", s.probe_exe);
    launch(command, 0, NULL, &r, NULL);
    check(r.exit_code == 3221225477u, "exit code 0xC0000005 passes through");

    PROCESS_INFORMATION envelope;
    int stopped = 0;
    swprintf(command, 2048, L"\"%ls\" probe sleep", s.probe_exe);
    if (launch(command, 0, NULL, &r, &envelope)) {
        const char *pid = strstr(r.out, "pid=");
        HANDLE child = pid ? OpenProcess(SYNCHRONIZE, FALSE, (DWORD)strtoul(pid + 4, NULL, 10)) : NULL;
        TerminateProcess(envelope.hProcess, 1);
        WaitForSingleObject(envelope.hProcess, 5000);
        stopped = child != NULL && WaitForSingleObject(child, 5000) == WAIT_OBJECT_0;
        if (child)
            CloseHandle(child);
        CloseHandle(envelope.hProcess);
        CloseHandle(envelope.hThread);
    }
    check(stopped, "terminating the envelope stops the program");

    swprintf(path, MAX_PATH, L"%ls\\unknown.exe", dir);
    swprintf(command, 2048, L"\"%ls\"", path);
    launch(command, 0, NULL, &r, NULL);
    check(r.exit_code == 9009 && strstr(r.err, "no target") != NULL, "a name without a target exits 9009 with a message");

    swprintf(path, MAX_PATH, L"%ls\\other.exe", dir);
    swprintf(command, 2048, L"\"%ls\"", path);
    launch(command, 0, NULL, &r, NULL);
    check(r.exit_code == 9009 && strstr(r.err, "cannot start") != NULL, "a missing target exits 9009 with a message");

    write_targets(&s, s.probe_exe);
    swprintf(command, 2048, L"\"%ls\" probe report 0", s.probe_exe);
    launch(command, 0, NULL, &r, NULL);
    check(r.exit_code == 9009 && strstr(r.err, "points back") != NULL, "a target that leads back to the envelope is refused");

    /* The envelope puts the target's path in front of the arguments, so a
     * command line that fits for the envelope can be too long for the target.
     * A target with a longer path than the envelope makes that case reachable. */
    wchar_t folder[MAX_PATH], target[MAX_PATH];
    swprintf(folder, MAX_PATH, L"%ls-target-with-a-longer-path", dir);
    swprintf(target, MAX_PATH, L"%ls\\target.exe", folder);
    CreateDirectoryW(folder, NULL);
    CopyFileW(self, target, FALSE);
    write_targets(&s, target);
    launch_rebuilt_length(&s, target, 32766, &r);
    check(r.exit_code == 0 && strcmp(r.out, "length=32766\n") == 0,
          "a command line of 32766 characters, the Windows limit, arrives whole");
    launch_rebuilt_length(&s, target, 32767, &r);
    check(r.exit_code == 9009 && strstr(r.err, "too long") != NULL,
          "one character more exits 9009 with a message");
    DeleteFileW(target);
    RemoveDirectoryW(folder);

    write_targets(&s, self);
    return failure_count();
}

/* ----------------------------------------------------------- runner role */

static int run(const wchar_t *hush)
{
    Sandbox s;
    Result r;
    wchar_t dir[MAX_PATH], self[MAX_PATH], command[2048], path[MAX_PATH];
    char own[32];
    const wchar_t *links[] = {L"probe.exe", L"unknown.exe", L"other.exe"};

    GetModuleFileNameW(NULL, self, MAX_PATH);
    make_sandbox(dir, L"hushhush-envelope-test");
    sandbox_paths(&s, dir);
    swprintf(path, MAX_PATH, L"%ls\\hushhush", dir);
    CreateDirectoryW(path, NULL);
    CreateDirectoryW(s.counts, NULL);
    for (size_t i = 0; i < sizeof links / sizeof links[0]; i++) {
        swprintf(path, MAX_PATH, L"%ls\\%ls", dir, links[i]);
        if (!CreateHardLinkW(path, hush, NULL) && !CopyFileW(hush, path, FALSE)) {
            printf("cannot place %ls in %ls\n", links[i], dir);
            return 1;
        }
    }
    write_targets(&s, self);

    /* Attached mode, checked here because this process has a console. */
    own_pid_marker(own, sizeof own);
    swprintf(command, 2048, L"\"%ls\" probe report 0", s.probe_exe);
    launch(command, 0, NULL, &r, NULL);
    check(strstr(r.out, own) != NULL, "attached mode shares the caller's console");
    check(file_size(s.count_file) == -1, "an attached launch is not counted");
    check(ctrl_c_reaches_program(&s), "Ctrl+C in the terminal stops the program");

    /* Hidden mode, checked by a copy of this program that has no console. */
    swprintf(command, 2048, L"\"%ls\" detached \"%ls\"", self, dir);
    int detached_failures = 0;
    if (launch(command, DETACHED_PROCESS, NULL, &r, NULL)) {
        fputs(r.out, stdout);
        detached_failures = (int)r.exit_code;
    } else {
        check(0, "start the detached checks");
    }

    for (size_t i = 0; i < sizeof links / sizeof links[0]; i++) {
        swprintf(path, MAX_PATH, L"%ls\\%ls", dir, links[i]);
        DeleteFileW(path);
    }
    DeleteFileW(s.targets);
    DeleteFileW(s.count_file);
    RemoveDirectoryW(s.counts);
    swprintf(path, MAX_PATH, L"%ls\\hushhush", dir);
    RemoveDirectoryW(path);
    RemoveDirectoryW(dir);

    int failures = failure_count() + detached_failures;
    printf("\n%d failure%s\n", failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc >= 2 && wcscmp(argv[1], L"probe") == 0)
        return probe(argc, argv);
    if (argc == 3 && wcscmp(argv[1], L"detached") == 0)
        return detached_checks(argv[2]);
    if (argc == 2)
        return run(argv[1]);
    fprintf(stderr, "usage: envelope_test <path to hush.exe>\n");
    return 2;
}
