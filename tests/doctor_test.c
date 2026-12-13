/*
 * Tests for `hushhush doctor`. Everything runs on a private desktop, so no
 * window reaches the user's screen. Instead of real consoles, this program
 * shows windows with the class names of the console host, Windows Terminal
 * and a pseudo console, and checks what doctor reports about them.
 *
 *   doctor_test <folder with hushhush.exe>   runs the checks
 *   doctor_test console <ms>                 shows a console host window
 *   doctor_test terminal <program>           shows a Windows Terminal window and
 *                                            starts <program> as the program it hosts
 *   doctor_test pseudo                       shows a pseudo console window
 *   doctor_test other <ms>                   shows a window doctor must ignore
 *
 * Exit code 0 means every check passed.
 */

#include "support.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define DOCTOR_SECONDS "5"

/* ------------------------------------------------------- look-alike roles */

static HWND create_window(const wchar_t *class_name, int width, int height)
{
    WNDCLASSW window_class = {.lpfnWndProc = DefWindowProcW, .lpszClassName = class_name};
    RegisterClassW(&window_class);
    HWND window = CreateWindowExW(WS_EX_NOACTIVATE, class_name, L"doctor test", WS_POPUP, 0, 0, width, height, NULL,
                                  NULL, NULL, NULL);
    ShowWindow(window, SW_SHOWNOACTIVATE);
    return window;
}

static void pump_messages(DWORD ms)
{
    ULONGLONG until = GetTickCount64() + ms;
    MSG message;
    while (GetTickCount64() < until) {
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&message);
        Sleep(10);
    }
}

static int show_window(const wchar_t *class_name, int width, int height, DWORD visible_ms)
{
    HWND window = create_window(class_name, width, height);
    pump_messages(visible_ms);
    DestroyWindow(window);
    return 0;
}

/* Starts a command on the given desktop, or on the caller's when NULL, with
 * stdout and stderr going to `output` when it is not NULL. */
static HANDLE start(const wchar_t *command, wchar_t *desktop, HANDLE output)
{
    static wchar_t mutable_command[2048];
    STARTUPINFOW startup = {.cb = sizeof startup, .lpDesktop = desktop};
    PROCESS_INFORMATION child;

    if (output) {
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = output;
        startup.hStdError = output;
    }
    wcsncpy(mutable_command, command, 2047);
    if (!CreateProcessW(NULL, mutable_command, NULL, NULL, output != NULL, 0, NULL, NULL, &startup, &child))
        return NULL;
    CloseHandle(child.hThread);
    return child.hProcess;
}

static void run_and_wait(const wchar_t *command, wchar_t *desktop)
{
    HANDLE process = start(command, desktop, NULL);
    if (process) {
        WaitForSingleObject(process, 10000);
        CloseHandle(process);
    }
}

static int terminal(const wchar_t *program)
{
    wchar_t command[1024];
    HWND window = create_window(L"CASCADIA_HOSTING_WINDOW_CLASS", 400, 300);
    pump_messages(300); /* the hosted program's pseudo console comes a little later, as with Windows Terminal */
    swprintf(command, 1024, L"\"%ls\" pseudo", program);
    run_and_wait(command, NULL);
    DestroyWindow(window);
    return 0;
}

/* ------------------------------------------------------------ the checks */

/* The line after "  1 x <lineage...", or NULL when there is no such entry. */
static const char *entry_details(const char *report, const char *lineage_start)
{
    char wanted[256];
    snprintf(wanted, sizeof wanted, "\n  1 x %s", lineage_start);
    const char *entry = strstr(report, wanted);
    if (entry == NULL)
        return NULL;
    const char *details = strchr(entry + 1, '\n');
    return details ? details + 1 : NULL;
}

static int run(const wchar_t *bin)
{
    wchar_t dir[MAX_PATH], self[MAX_PATH], hosted[MAX_PATH], report_path[MAX_PATH], command[2048];
    wchar_t desktop_name[64], desktop[96];
    static char report[16384];

    GetModuleFileNameW(NULL, self, MAX_PATH);
    make_sandbox(dir, L"hushhush-doctor-test");
    swprintf(hosted, MAX_PATH, L"%ls\\hosted_program.exe", dir);
    swprintf(report_path, MAX_PATH, L"%ls\\report.txt", dir);
    CopyFileW(self, hosted, FALSE);

    swprintf(desktop_name, 64, L"hushhush-doctor-test-%lu", GetCurrentProcessId());
    swprintf(desktop, 96, L"winsta0\\%ls", desktop_name);
    HDESK private_desktop = CreateDesktopW(desktop_name, NULL, NULL, 0, GENERIC_ALL, NULL);
    if (private_desktop == NULL) {
        printf("cannot create a private desktop (error %lu)\n", GetLastError());
        return 1;
    }

    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof inherit, .bInheritHandle = TRUE};
    HANDLE report_file = CreateFileW(report_path, GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, 0, NULL);
    swprintf(command, 2048, L"\"%ls\\hushhush.exe\" doctor " DOCTOR_SECONDS, bin);
    HANDLE doctor = start(command, desktop, report_file);
    CloseHandle(report_file);
    check(doctor != NULL, "doctor starts");

    Sleep(1000); /* time to set up the hooks */
    swprintf(command, 2048, L"\"%ls\" console 400", self);
    run_and_wait(command, desktop);
    swprintf(command, 2048, L"\"%ls\" other 400", self);
    run_and_wait(command, desktop);
    swprintf(command, 2048, L"\"%ls\" terminal \"%ls\"", self, hosted);
    run_and_wait(command, desktop);

    DWORD exit_code = 1;
    int finished = doctor && WaitForSingleObject(doctor, 15000) == WAIT_OBJECT_0;
    if (doctor) {
        if (!finished)
            TerminateProcess(doctor, 1);
        GetExitCodeProcess(doctor, &exit_code);
        CloseHandle(doctor);
    }
    check(finished && exit_code == 0, "doctor stops by itself after the given time and exits 0");

    FILE *f = _wfopen(report_path, L"rb");
    size_t length = f ? fread(report, 1, sizeof report - 1, f) : 0;
    report[length] = 0;
    if (f)
        fclose(f);

    check(strstr(report, "2 console windows appeared in " DOCTOR_SECONDS " s.") != NULL,
          "a console host and a terminal window are counted; other windows are not");
    const char *console = entry_details(report, "doctor_test.exe < doctor_test.exe");
    int visible_ms = console && strncmp(console, "      console host, visible ", 28) == 0 ? atoi(console + 28) : -1;
    check(visible_ms >= 300 && visible_ms <= 2000,
          "a console host window is reported with its program, its parents and how long it was visible");
    const char *hosted_entry = entry_details(report, "hosted_program.exe < doctor_test.exe");
    check(hosted_entry && strncmp(hosted_entry, "      Windows Terminal", 22) == 0,
          "a Windows Terminal window is reported with the program it hosts, not WindowsTerminal.exe");
    if (failure_count() > 0)
        printf("\ndoctor reported:\n%s\n", report);

    CloseDesktop(private_desktop);
    DeleteFileW(hosted);
    DeleteFileW(report_path);
    RemoveDirectoryW(dir);

    int failures = failure_count();
    printf("\n%d failure%s\n", failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc == 3 && wcscmp(argv[1], L"console") == 0)
        return show_window(L"ConsoleWindowClass", 400, 300, (DWORD)wcstoul(argv[2], NULL, 10));
    if (argc == 3 && wcscmp(argv[1], L"other") == 0)
        return show_window(L"HushHushOtherWindow", 400, 300, (DWORD)wcstoul(argv[2], NULL, 10));
    if (argc == 3 && wcscmp(argv[1], L"terminal") == 0)
        return terminal(argv[2]);
    if (argc == 2 && wcscmp(argv[1], L"pseudo") == 0)
        return show_window(L"PseudoConsoleWindow", 0, 0, 300);
    if (argc == 2)
        return run(argv[1]);
    printf("usage: doctor_test <folder with hushhush.exe>\n");
    return 2;
}
