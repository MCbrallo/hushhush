/*
 * hush.exe, the Hush Hush envelope.
 *
 * It is installed as hard links named after console programs (bash.exe,
 * cmd.exe, git.exe and so on) in a private folder. An agent configured by
 * `hushhush install` starts one of those links instead of the real program.
 *
 * This executable uses the GUI subsystem, so Windows never creates a console
 * for it. It then starts the real program in one of two ways:
 *
 *   attached  The caller has a console: an interactive terminal, or an agent
 *             that already runs inside a hidden console. The program joins
 *             that console and behaves as if it had been started directly.
 *
 *   hidden    The caller has no console. The program is started with
 *             CREATE_NO_WINDOW, so its console has no window.
 *
 * Standard handles are handed over unchanged, the program runs in a job that
 * is closed if the envelope is terminated, and the envelope exits with the
 * program's exit code. Hidden launches are counted for `hushhush status`.
 *
 * The file is built without the C runtime. That makes the process start in
 * about 12 ms instead of 40 ms on a typical machine (see docs/design.md).
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define EXIT_ENVELOPE_ERROR 9009          /* what cmd.exe returns for "not found" */
#define TARGETS_FILE        L"targets.txt" /* name=path lines, UTF-8 */
#define TARGETS_MAX_BYTES   16384
#define AGENT_MAX           32
#define COMMAND_CAP         32767         /* CreateProcess limit, terminating null included */

static wchar_t wlower(wchar_t c)
{
    return (c >= L'A' && c <= L'Z') ? (wchar_t)(c + 32) : c;
}

/* Appends src to dst. Returns 0 if the result would not fit in cap. */
static int wappend(wchar_t *dst, int cap, const wchar_t *src)
{
    int n = lstrlenW(dst), m = lstrlenW(src);
    if (n + m + 1 > cap)
        return 0;
    for (int i = 0; i <= m; i++)
        dst[n + i] = src[i];
    return 1;
}

static void write_error(const char *message)
{
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    DWORD written;

    if (err == NULL || err == INVALID_HANDLE_VALUE)
        return;
    WriteFile(err, "hush: ", 6, &written, NULL);
    WriteFile(err, message, (DWORD)lstrlenA(message), &written, NULL);
    WriteFile(err, "\r\n", 2, &written, NULL);
}

/* The arguments as received, without the program name, so they reach the
 * real program byte for byte. CommandLineToArgvW would lose that guarantee. */
static const wchar_t *arguments_after_program(const wchar_t *cmdline)
{
    if (*cmdline == L'"') {
        cmdline++;
        while (*cmdline && *cmdline != L'"')
            cmdline++;
        if (*cmdline)
            cmdline++;
    } else {
        while (*cmdline && *cmdline != L' ' && *cmdline != L'\t')
            cmdline++;
    }
    return cmdline;
}

/* Looks up the line "<name>=<path>" in targets.txt next to this executable
 * and copies the path into target. The comparison of names ignores case. */
static int find_target(const wchar_t *self_dir, const wchar_t *name, wchar_t *target, int cap)
{
    static char raw[TARGETS_MAX_BYTES];
    static wchar_t text[TARGETS_MAX_BYTES];
    wchar_t path[MAX_PATH] = L"";
    DWORD got = 0;
    int found = 0;

    if (!wappend(path, MAX_PATH, self_dir) || !wappend(path, MAX_PATH, TARGETS_FILE))
        return 0;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return 0;
    ReadFile(file, raw, sizeof raw - 1, &got, NULL);
    CloseHandle(file);
    raw[got] = 0;
    if (!MultiByteToWideChar(CP_UTF8, 0, raw, -1, text, TARGETS_MAX_BYTES))
        return 0;

    for (wchar_t *line = text; *line && !found;) {
        wchar_t *end = line;
        while (*end && *end != L'\n' && *end != L'\r')
            end++;
        wchar_t *next = *end ? end + 1 : end;
        *end = 0;

        int i = 0;
        while (name[i] && wlower(line[i]) == wlower(name[i]))
            i++;
        if (name[i] == 0 && line[i] == L'=') {
            target[0] = 0;
            found = wappend(target, cap, line + i + 1);
        }
        line = next;
    }
    return found;
}

/* A target inside the envelope's own folder would start the envelope again. */
static int is_inside(const wchar_t *dir, const wchar_t *path)
{
    int i = 0;
    while (dir[i] && wlower(dir[i]) == wlower(path[i]))
        i++;
    return dir[i] == 0;
}

/* Appends one byte to %LOCALAPPDATA%\hushhush\counts\YYYY-MM-DD.<agent>.
 * The file size is the count. Appends are atomic, so there is no lock and no
 * read. Only dates and agent names are stored, never commands or paths. */
static void count_hidden_launch(void)
{
    wchar_t path[MAX_PATH], agent[AGENT_MAX];
    wchar_t day[] = L"\\0000-00-00.";
    SYSTEMTIME now;
    DWORD written;

    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return;
    n = GetEnvironmentVariableW(L"HUSHHUSH_AGENT", agent, AGENT_MAX);
    if (n == 0 || n >= AGENT_MAX)
        lstrcpyW(agent, L"other");
    for (int i = 0; agent[i]; i++) {
        wchar_t c = agent[i];
        int safe = (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-';
        if (!safe)
            return;
    }

    GetLocalTime(&now);
    day[1] = (wchar_t)(L'0' + now.wYear / 1000);
    day[2] = (wchar_t)(L'0' + now.wYear / 100 % 10);
    day[3] = (wchar_t)(L'0' + now.wYear / 10 % 10);
    day[4] = (wchar_t)(L'0' + now.wYear % 10);
    day[6] = (wchar_t)(L'0' + now.wMonth / 10);
    day[7] = (wchar_t)(L'0' + now.wMonth % 10);
    day[9] = (wchar_t)(L'0' + now.wDay / 10);
    day[10] = (wchar_t)(L'0' + now.wDay % 10);

    if (!wappend(path, MAX_PATH, L"\\hushhush\\counts") || !wappend(path, MAX_PATH, day) ||
        !wappend(path, MAX_PATH, agent))
        return;
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    WriteFile(file, "1", 1, &written, NULL);
    CloseHandle(file);
}

/* Ctrl+C and Ctrl+Break reach every process on the console, the program
 * included. The envelope lets the program decide and ends when it ends.
 * A handler is used instead of SetConsoleCtrlHandler(NULL, TRUE) because
 * that flag would be inherited and the program would ignore Ctrl+C too. */
static BOOL WINAPI leave_ctrl_c_to_program(DWORD signal)
{
    return signal == CTRL_C_EVENT || signal == CTRL_BREAK_EVENT;
}

static HANDLE job_that_kills_on_close(void)
{
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};

    if (job == NULL)
        return NULL;
    /* BREAKAWAY_OK keeps CREATE_BREAKAWAY_FROM_JOB working for programs that
     * start long lived background processes, as they could without us. */
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) {
        CloseHandle(job);
        return NULL;
    }
    return job;
}

static DWORD run(void)
{
    static wchar_t self[MAX_PATH], self_dir[MAX_PATH], target[MAX_PATH];
    static wchar_t command[COMMAND_CAP];

    DWORD n = GetModuleFileNameW(NULL, self, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        write_error("cannot read its own path");
        return EXIT_ENVELOPE_ERROR;
    }
    int slash = (int)n;
    while (slash > 0 && self[slash - 1] != L'\\')
        slash--;
    for (int i = 0; i < slash; i++)
        self_dir[i] = self[i];
    self_dir[slash] = 0;

    if (!find_target(self_dir, self + slash, target, MAX_PATH)) {
        write_error("no target for this name in targets.txt. Run `hushhush install` again.");
        return EXIT_ENVELOPE_ERROR;
    }
    if (is_inside(self_dir, target)) {
        write_error("target points back into the Hush Hush folder");
        return EXIT_ENVELOPE_ERROR;
    }

    command[0] = 0;
    if (!wappend(command, COMMAND_CAP, L"\"") || !wappend(command, COMMAND_CAP, target) ||
        !wappend(command, COMMAND_CAP, L"\"") || !wappend(command, COMMAND_CAP, arguments_after_program(GetCommandLineW()))) {
        write_error("command line too long");
        return EXIT_ENVELOPE_ERROR;
    }

    STARTUPINFOW received, startup = {0};
    GetStartupInfoW(&received);
    startup.cb = sizeof startup;
    if (received.dwFlags & STARTF_USESTDHANDLES) {
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = received.hStdInput;
        startup.hStdOutput = received.hStdOutput;
        startup.hStdError = received.hStdError;
    }

    BOOL attached = AttachConsole(ATTACH_PARENT_PROCESS);
    if (attached)
        SetConsoleCtrlHandler(leave_ctrl_c_to_program, TRUE);
    DWORD flags = CREATE_SUSPENDED | (attached ? 0 : CREATE_NO_WINDOW);

    PROCESS_INFORMATION child;
    if (!CreateProcessW(target, command, NULL, NULL, TRUE, flags, NULL, NULL, &startup, &child)) {
        write_error("cannot start the target program");
        return EXIT_ENVELOPE_ERROR;
    }

    /* Without a job the program still runs. It just would not be stopped
     * together with a terminated envelope. */
    HANDLE job = job_that_kills_on_close();
    if (job != NULL)
        AssignProcessToJobObject(job, child.hProcess);
    ResumeThread(child.hThread);
    CloseHandle(child.hThread);

    if (!attached)
        count_hidden_launch();

    DWORD code = EXIT_ENVELOPE_ERROR;
    WaitForSingleObject(child.hProcess, INFINITE);
    GetExitCodeProcess(child.hProcess, &code);
    CloseHandle(child.hProcess);
    return code;
}

void __stdcall hush_entry(void)
{
    ExitProcess(run());
}
