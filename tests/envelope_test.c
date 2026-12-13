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

#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ---------------------------------------------------------------- probe */

/* probe report <code> [args]  prints console state and arguments, exits <code>
 * probe echo                  copies stdin to stdout, writes "err" to stderr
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

typedef struct {
    DWORD exit_code;
    char out[8192];
    char err[1024];
} Result;

static int failures;

static void check(int ok, const char *name)
{
    printf("%s  %s\n", ok ? "pass" : "FAIL", name);
    fflush(stdout);
    if (!ok)
        failures++;
}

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

static void read_all(HANDLE pipe, char *buffer, DWORD cap)
{
    DWORD total = 0, got;
    while (total + 1 < cap && ReadFile(pipe, buffer + total, cap - 1 - total, &got, NULL) && got > 0)
        total += got;
    buffer[total] = 0;
}

/* Starts a command with pipes for all three standard handles and waits for
 * it, unless keep is given: then only the first output is read and the
 * process is handed back running. */
static int launch(const wchar_t *command, DWORD flags, const char *input, Result *result, PROCESS_INFORMATION *keep)
{
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    HANDLE in_read, in_write, out_read, out_write, err_read, err_write;
    CreatePipe(&in_read, &in_write, &inherit, 0);
    CreatePipe(&out_read, &out_write, &inherit, 0);
    CreatePipe(&err_read, &err_write, &inherit, 0);
    SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_read, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW startup = {0};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = in_read;
    startup.hStdOutput = out_write;
    startup.hStdError = err_write;

    wchar_t mutable_command[2048];
    wcsncpy(mutable_command, command, 2047);
    mutable_command[2047] = 0;
    PROCESS_INFORMATION child;
    BOOL started = CreateProcessW(NULL, mutable_command, NULL, NULL, TRUE, flags, NULL, NULL, &startup, &child);
    CloseHandle(in_read);
    CloseHandle(out_write);
    CloseHandle(err_write);
    memset(result, 0, sizeof *result);
    if (!started) {
        CloseHandle(in_write);
        CloseHandle(out_read);
        CloseHandle(err_read);
        return 0;
    }

    DWORD written;
    if (input)
        WriteFile(in_write, input, (DWORD)strlen(input), &written, NULL);
    CloseHandle(in_write);

    if (keep) {
        DWORD got = 0;
        ReadFile(out_read, result->out, sizeof result->out - 1, &got, NULL);
        result->out[got] = 0;
        *keep = child;
    } else {
        read_all(out_read, result->out, sizeof result->out);
        read_all(err_read, result->err, sizeof result->err);
        WaitForSingleObject(child.hProcess, INFINITE);
        GetExitCodeProcess(child.hProcess, &result->exit_code);
        CloseHandle(child.hProcess);
        CloseHandle(child.hThread);
    }
    CloseHandle(out_read);
    CloseHandle(err_read);
    return 1;
}

static long file_size(const wchar_t *path)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &data))
        return -1;
    return (long)data.nFileSizeLow;
}

/* " <pid> ", as the probe lists the processes that share its console. */
static void own_pid_marker(char *marker, size_t cap)
{
    snprintf(marker, cap, " %lu ", GetCurrentProcessId());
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
    write_targets(&s, self);

    return failures;
}

/* ----------------------------------------------------------- runner role */

static int run(const wchar_t *hush)
{
    Sandbox s;
    Result r;
    wchar_t temp[MAX_PATH], dir[MAX_PATH], self[MAX_PATH], command[2048], path[MAX_PATH];
    char own[32];
    const wchar_t *links[] = {L"probe.exe", L"unknown.exe", L"other.exe"};

    GetModuleFileNameW(NULL, self, MAX_PATH);
    GetTempPathW(MAX_PATH, temp);
    swprintf(dir, MAX_PATH, L"%lshushhush-test-%lu", temp, GetCurrentProcessId());
    CreateDirectoryW(dir, NULL);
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

    /* Hidden mode, checked by a copy of this program that has no console. */
    swprintf(command, 2048, L"\"%ls\" detached \"%ls\"", self, dir);
    if (launch(command, DETACHED_PROCESS, NULL, &r, NULL)) {
        fputs(r.out, stdout);
        failures += (int)r.exit_code;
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
