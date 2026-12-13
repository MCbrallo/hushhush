/*
 * hushhush.exe, the command line tool: install, uninstall, status and doctor.
 * Every change it makes is recorded in %LOCALAPPDATA%\hushhush\state.json so
 * that uninstall can undo exactly that change and nothing else.
 */

#include "claude.h"
#include "console_host.h"
#include "doctor.h"
#include "envelopes.h"
#include "files.h"
#include "json.h"

#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VERSION "0.1.0"

static const char usage[] =
    "Hush Hush " VERSION ". Stops AI agents from opening console windows on Windows.\n"
    "\n"
    "usage: hushhush <command> [options]\n"
    "\n"
    "  install          set up the envelopes and configure installed agents\n"
    "    --shells       route Claude Code's bash and cmd through the envelope\n"
    "                   (default when the Claude desktop app is installed)\n"
    "    --no-shells    do not, even if the Claude desktop app is installed\n"
    "    --console-host make the classic console host the default terminal\n"
    "  uninstall        undo every change and remove Hush Hush's files\n"
    "  status           show what is installed and configured\n"
    "  doctor [seconds] watch for console windows (60 s by default) and report\n"
    "                   which program opened each one and what started it\n"
    "  version          print the version\n";

static Json *load_state(void)
{
    wchar_t path[PATH_CAP];
    char *text, error[128];
    size_t length;
    hushhush_dir(path, L"state.json");
    int found = read_file(path, &text, &length);
    if (found == 0)
        return json_new_object();
    Json *state = found > 0 ? json_parse(text, length, error, sizeof error) : NULL;
    if (found > 0)
        free(text);
    if (state == NULL || state->type != JSON_OBJECT) {
        fwprintf(stderr, L"%ls is damaged; nothing was changed\n", path);
        exit(1);
    }
    return state;
}

static int save_state(const Json *state)
{
    wchar_t path[PATH_CAP], dir[PATH_CAP];
    hushhush_dir(dir, NULL);
    hushhush_dir(path, L"state.json");
    if (json_is_empty(state)) {
        DeleteFileW(path);
        return 1;
    }
    char *text = json_write(state);
    int ok = make_dirs(dir) && write_file(path, text, strlen(text));
    free(text);
    if (!ok)
        fwprintf(stderr, L"cannot write %ls\n", path);
    return ok;
}

static int install(int argc, wchar_t **argv)
{
    int shells = claude_desktop_installed(), console_host = 0;
    for (int i = 2; i < argc; i++) {
        if (wcscmp(argv[i], L"--shells") == 0)
            shells = 1;
        else if (wcscmp(argv[i], L"--no-shells") == 0)
            shells = 0;
        else if (wcscmp(argv[i], L"--console-host") == 0)
            console_host = 1;
        else {
            fwprintf(stderr, L"unknown option %ls\n\n%hs", argv[i], usage);
            return 2;
        }
    }

    Tool tools[TOOL_COUNT];
    find_tools(tools);
    if (!install_envelopes(tools))
        return 1;
    wchar_t bin[PATH_CAP];
    hushhush_dir(bin, L"bin");
    wprintf(L"Envelopes          %ls\n", bin);
    for (int i = 0; i < TOOL_COUNT; i++)
        if (tools[i].target[0])
            wprintf(L"                   %-15ls %ls\n", tools[i].name, tools[i].target);

    Json *state = load_state();
    int ok = claude_install(state, shells, tools);
    if (ok && console_host)
        ok = console_host_install(state);
    ok &= save_state(state);
    json_free(state);
    if (!ok)
        return 1;
    wprintf(L"\nDone. Restart running agents so they read the new settings.\n");
    return 0;
}

static int uninstall(void)
{
    Json *state = load_state();
    int ok = claude_uninstall(state);
    ok &= console_host_uninstall(state);
    ok &= save_state(state);
    json_free(state);
    if (!ok) {
        fwprintf(stderr, L"\nSome changes could not be undone; Hush Hush's files were kept.\n");
        return 1;
    }
    wchar_t dir[PATH_CAP];
    hushhush_dir(dir, NULL);
    if (!remove_tree(dir))
        wprintf(L"\nSome files in %ls are in use and were left behind; delete the folder later.\n", dir);
    wprintf(L"\nHush Hush is uninstalled.\n");
    return 0;
}

static long today_count(void)
{
    wchar_t pattern[PATH_CAP];
    WIN32_FIND_DATAW found;
    SYSTEMTIME now;
    long total = 0;
    GetLocalTime(&now);
    wchar_t day[32];
    swprintf(day, 32, L"counts\\%04u-%02u-%02u.*", now.wYear, now.wMonth, now.wDay);
    hushhush_dir(pattern, day);
    HANDLE search = FindFirstFileW(pattern, &found);
    if (search == INVALID_HANDLE_VALUE)
        return 0;
    do
        total += (long)found.nFileSizeLow;
    while (FindNextFileW(search, &found));
    FindClose(search);
    return total;
}

static int status(void)
{
    Tool tools[TOOL_COUNT];
    wchar_t link[PATH_CAP];
    if (read_envelopes(tools) == 0) {
        wprintf(L"Envelopes          not installed\n");
    } else {
        long hidden = today_count();
        wprintf(L"Envelopes          %ld launch%ls hidden today\n", hidden, hidden == 1 ? L"" : L"es");
        for (int i = 0; i < TOOL_COUNT; i++) {
            if (tools[i].target[0] == 0)
                continue;
            envelope_path(link, tools[i].name);
            const wchar_t *problem = !file_exists(link)            ? L"  (envelope missing)"
                                     : !file_exists(tools[i].target) ? L"  (program not found)"
                                                                     : L"";
            wprintf(L"                   %-15ls %ls%ls\n", tools[i].name, tools[i].target, problem);
        }
    }
    Json *state = load_state();
    claude_status(state);
    console_host_status(state);
    json_free(state);
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    /* Wide text goes to a console as UTF-16 and to files and pipes as UTF-8. */
    _setmode(_fileno(stdout), GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_CHAR ? _O_U16TEXT : _O_U8TEXT);
    _setmode(_fileno(stderr), GetFileType(GetStdHandle(STD_ERROR_HANDLE)) == FILE_TYPE_CHAR ? _O_U16TEXT : _O_U8TEXT);
    if (argc >= 2 && wcscmp(argv[1], L"install") == 0)
        return install(argc, argv);
    if (argc == 2 && wcscmp(argv[1], L"uninstall") == 0)
        return uninstall();
    if (argc == 2 && wcscmp(argv[1], L"status") == 0)
        return status();
    if ((argc == 2 || argc == 3) && wcscmp(argv[1], L"doctor") == 0) {
        wchar_t *end = NULL;
        unsigned long seconds = argc == 3 ? wcstoul(argv[2], &end, 10) : 60;
        if (argc == 3 && (*end != 0 || seconds == 0 || seconds > 86400)) {
            fwprintf(stderr, L"doctor takes a number of seconds from 1 to 86400\n");
            return 2;
        }
        return doctor((unsigned)seconds);
    }
    if (argc == 2 && wcscmp(argv[1], L"version") == 0) {
        wprintf(L"%hs\n", VERSION);
        return 0;
    }
    fwprintf(argc >= 2 && wcscmp(argv[1], L"help") != 0 ? stderr : stdout, L"%hs", usage);
    return argc >= 2 && wcscmp(argv[1], L"help") == 0 ? 0 : 2;
}
