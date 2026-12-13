/*
 * Tests for hushhush.exe install, uninstall and status. Run on Windows:
 *
 *     cli_test.exe zig-out\bin [--console-host]
 *
 * The folder must hold hushhush.exe and hush.exe. Every scenario runs in a
 * sandbox: LOCALAPPDATA and CLAUDE_CONFIG_DIR point into a temporary folder,
 * so the user's real settings are never read or written. --console-host also
 * tests the default terminal option, which changes the real user setting for
 * a moment and checks that it is restored exactly.
 */

#include "support.h"
#include "../src/cli/files.h"
#include "../src/cli/json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static wchar_t cli[MAX_PATH], sandbox[MAX_PATH], local[MAX_PATH], claude_dir[MAX_PATH], settings[MAX_PATH];

/* A settings file with the shapes found in real ones: nested objects, arrays,
 * numbers in several forms, escapes, non-ASCII text, an env block with a
 * variable of the user's and a COMSPEC that Hush Hush will replace. */
static const char original_settings[] =
    "{\n"
    "  \"model\": \"opus\",\n"
    "  \"effortLevel\": \"high\",\n"
    "  \"cleanupPeriodDays\": 30,\n"
    "  \"ratio\": -1.5e3,\n"
    "  \"permissions\": {\n"
    "    \"allow\": [\n"
    "      \"Bash(git status)\",\n"
    "      \"Read(C:\\\\Users\\\\caf\xc3\xa9\\\\**)\"\n"
    "    ],\n"
    "    \"deny\": []\n"
    "  },\n"
    "  \"note\": \"line\\nbreak \\\"quoted\\\" \\u00e9\",\n"
    "  \"enabled\": true,\n"
    "  \"nothing\": null,\n"
    "  \"env\": {\n"
    "    \"MY_VAR\": \"keep me\",\n"
    "    \"COMSPEC\": \"C:\\\\Tools\\\\mycmd.exe\"\n"
    "  }\n"
    "}\n";

static int run_cli(const wchar_t *arguments, Result *r)
{
    wchar_t command[1024];
    swprintf(command, 1024, L"\"%ls\" %ls", cli, arguments);
    return launch(command, 0, NULL, r, NULL) && r->exit_code == 0;
}

static void write_text(const wchar_t *path, const char *text)
{
    FILE *f = _wfopen(path, L"wb");
    fputs(text, f);
    fclose(f);
}

static int file_equals(const wchar_t *path, const char *expected)
{
    char *data;
    size_t length;
    if (read_file(path, &data, &length) != 1)
        return 0;
    int same = length == strlen(expected) && memcmp(data, expected, length) == 0;
    free(data);
    return same;
}

static Json *load_json(const wchar_t *path)
{
    char *data, error[128];
    size_t length;
    if (read_file(path, &data, &length) != 1)
        return NULL;
    Json *root = json_parse(data, length, error, sizeof error);
    free(data);
    return root;
}

static const char *env_value(const Json *root, const char *name)
{
    return json_get_string(json_get(root, "env"), name);
}

static int same(const char *text, const char *expected)
{
    return text != NULL && strcmp(text, expected) == 0;
}

static int ends_with(const char *text, const char *suffix)
{
    size_t a = text ? strlen(text) : 0, b = strlen(suffix);
    return text && a >= b && _stricmp(text + a - b, suffix) == 0;
}

static int hushhush_dir_exists(void)
{
    wchar_t path[MAX_PATH];
    swprintf(path, MAX_PATH, L"%ls\\hushhush", local);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static void scenario_no_settings_file(void)
{
    Result r;
    puts("\nno settings.json yet");
    DeleteFileW(settings);
    check(run_cli(L"install --shells", &r), "install succeeds");
    Json *root = load_json(settings);
    check(root != NULL, "settings.json is created");
    check(root && same(env_value(root, "HUSHHUSH_AGENT"), "claude-code"), "env.HUSHHUSH_AGENT is claude-code");
    check(root && ends_with(env_value(root, "CLAUDE_CODE_GIT_BASH_PATH"), "\\hushhush\\bin\\bash.exe"),
          "env.CLAUDE_CODE_GIT_BASH_PATH points at the envelope");
    check(root && ends_with(env_value(root, "COMSPEC"), "\\hushhush\\bin\\cmd.exe"), "env.COMSPEC points at the envelope");
    json_free(root);

    wchar_t command[1024];
    swprintf(command, 1024, L"\"%ls\\hushhush\\bin\\cmd.exe\" /d /c echo through the envelope", local);
    launch(command, 0, NULL, &r, NULL);
    check(r.exit_code == 0 && strstr(r.out, "through the envelope") != NULL, "the installed cmd.exe envelope runs cmd");
    /* Counting needs a caller without a console, like a desktop agent. */
    wchar_t self[MAX_PATH], detached[1200];
    GetModuleFileNameW(NULL, self, MAX_PATH);
    swprintf(detached, 1200, L"\"%ls\" run-detached %ls", self, command);
    launch(detached, DETACHED_PROCESS, NULL, &r, NULL);
    check(r.exit_code == 0 && strstr(r.out, "through the envelope") != NULL, "it also runs for a caller without a console");
    run_cli(L"status", &r);
    check(strstr(r.out, "1 launch hidden today") != NULL, "status counts the hidden launch");
    check(strstr(r.out, "env.COMSPEC") != NULL, "status lists the Claude Code settings");

    check(run_cli(L"uninstall", &r), "uninstall succeeds");
    check(GetFileAttributesW(settings) == INVALID_FILE_ATTRIBUTES, "settings.json created by install is removed");
    check(!hushhush_dir_exists(), "the Hush Hush folder is removed");
}

static void scenario_untouched_settings(void)
{
    Result r;
    puts("\nexisting settings, unchanged after install");
    write_text(settings, original_settings);
    check(run_cli(L"install --shells", &r), "install succeeds");
    Json *root = load_json(settings);
    check(root && same(json_get_string(root, "model"), "opus") && same(env_value(root, "MY_VAR"), "keep me"),
          "other settings are kept");
    check(root && json_get(root, "ratio") && same(json_get(root, "ratio")->text, "-1.5e3"), "numbers keep their original form");
    check(root && same(json_get_string(root, "note"), "line\nbreak \"quoted\" \xc3\xa9"), "escapes and Unicode survive");
    check(root && ends_with(env_value(root, "COMSPEC"), "\\hushhush\\bin\\cmd.exe"), "the user's COMSPEC is replaced");
    json_free(root);
    check(run_cli(L"uninstall", &r), "uninstall succeeds");
    check(file_equals(settings, original_settings), "settings.json is restored byte for byte");
}

static void scenario_user_edits_after_install(void)
{
    Result r;
    puts("\nexisting settings, edited by the user after install");
    write_text(settings, original_settings);
    run_cli(L"install --shells", &r);
    Json *root = load_json(settings);
    json_set_string(root, "theme", "dark");
    json_set_string(json_get(root, "env"), "ADDED_LATER", "yes");
    char *edited = json_write(root);
    write_text(settings, edited);
    free(edited);
    json_free(root);

    check(run_cli(L"uninstall", &r), "uninstall succeeds");
    root = load_json(settings);
    check(root && same(json_get_string(root, "theme"), "dark"), "the user's new setting is kept");
    check(root && same(env_value(root, "ADDED_LATER"), "yes"), "the user's new variable is kept");
    check(root && same(env_value(root, "COMSPEC"), "C:\\Tools\\mycmd.exe"), "the user's COMSPEC is put back");
    check(root && env_value(root, "HUSHHUSH_AGENT") == NULL && env_value(root, "CLAUDE_CODE_GIT_BASH_PATH") == NULL,
          "Hush Hush's variables are gone");
    json_free(root);
}

static void scenario_install_twice(void)
{
    Result r;
    puts("\ninstall run twice");
    write_text(settings, original_settings);
    check(run_cli(L"install --shells", &r) && run_cli(L"install", &r), "both installs succeed");
    Json *root = load_json(settings);
    check(root && env_value(root, "CLAUDE_CODE_GIT_BASH_PATH") == NULL && same(env_value(root, "COMSPEC"), "C:\\Tools\\mycmd.exe"),
          "the second install replaces the first one's choices");
    check(strstr(r.out, "restored") == NULL, "the second install does not report a restore");
    json_free(root);
    check(run_cli(L"uninstall", &r), "uninstall succeeds");
    check(file_equals(settings, original_settings), "settings.json is restored byte for byte");
}

static void scenario_broken_settings(void)
{
    Result r;
    static const char broken[] = "{ \"model\": \"opus\", }\n";
    puts("\nbroken settings.json");
    write_text(settings, broken);
    run_cli(L"install", &r);
    check(r.exit_code != 0 && strstr(r.err, "not a JSON object") != NULL, "install refuses with a clear message");
    check(file_equals(settings, broken), "the broken file is left untouched");
    run_cli(L"uninstall", &r);
    check(!hushhush_dir_exists(), "uninstall cleans up the partial install");
}

static void scenario_symbolic_link(void)
{
    Result r;
    wchar_t dotfiles[MAX_PATH], target[MAX_PATH];
    puts("\nsettings.json as a symbolic link to a dotfiles folder");
    swprintf(dotfiles, MAX_PATH, L"%ls\\dotfiles", sandbox);
    swprintf(target, MAX_PATH, L"%ls\\settings.json", dotfiles);
    CreateDirectoryW(dotfiles, NULL);
    write_text(target, original_settings);
    DeleteFileW(settings);
    if (!CreateSymbolicLinkW(settings, target, SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        puts("skip  symbolic links need Developer Mode or administrator rights");
        return;
    }
    check(run_cli(L"install --shells", &r), "install succeeds");
    Json *root = load_json(target);
    check(root && same(env_value(root, "HUSHHUSH_AGENT"), "claude-code"), "the linked file is changed");
    json_free(root);
    check(GetFileAttributesW(settings) & FILE_ATTRIBUTE_REPARSE_POINT, "settings.json is still a link");
    check(run_cli(L"uninstall", &r), "uninstall succeeds");
    check(file_equals(target, original_settings) && (GetFileAttributesW(settings) & FILE_ATTRIBUTE_REPARSE_POINT),
          "the linked file is restored byte for byte and the link is kept");
    DeleteFileW(settings);
    DeleteFileW(target);
    RemoveDirectoryW(dotfiles);
}

static void scenario_damaged_state(void)
{
    Result r;
    wchar_t state[MAX_PATH], folder[MAX_PATH];
    puts("\ndamaged state.json");
    write_text(settings, original_settings);
    run_cli(L"install", &r);
    swprintf(state, MAX_PATH, L"%ls\\hushhush\\state.json", local);
    write_text(state, "{ \"claude-code\": { \"settings\": 5 } }\n");
    run_cli(L"status", &r);
    check(strstr(r.out, "damaged") != NULL, "status reports the damaged record");
    run_cli(L"uninstall", &r);
    check(r.exit_code != 0 && strstr(r.err, "damaged") != NULL, "uninstall refuses with a clear message");
    swprintf(folder, MAX_PATH, L"%ls\\hushhush", local);
    remove_tree(folder);
    write_text(settings, original_settings);
}

static void scenario_console_host(void)
{
    Result r;
    HKEY key;
    wchar_t before[2][64] = {L"", L""}, after[2][64] = {L"", L""};
    const wchar_t *names[2] = {L"DelegationConsole", L"DelegationTerminal"};
    puts("\ndefault terminal option (real user setting)");
    DeleteFileW(settings);

    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            check(run_cli(L"install --console-host", &r), "install --console-host succeeds");
            wchar_t value[64] = L"";
            DWORD size = sizeof value;
            RegGetValueW(HKEY_CURRENT_USER, L"Console\\%%Startup", names[0], RRF_RT_REG_SZ, NULL, value, &size);
            check(_wcsicmp(value, L"{B23D10C0-E52E-411E-9D5B-C09FDF709C7D}") == 0, "the console host is the default terminal");
            check(run_cli(L"uninstall", &r), "uninstall succeeds");
        }
        wchar_t (*into)[64] = pass == 0 ? before : after;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Console\\%%Startup", 0, KEY_READ, &key) == ERROR_SUCCESS) {
            for (int i = 0; i < 2; i++) {
                DWORD size = sizeof into[i];
                if (RegQueryValueExW(key, names[i], NULL, NULL, (BYTE *)into[i], &size) != ERROR_SUCCESS)
                    wcscpy(into[i], L"(absent)");
            }
            RegCloseKey(key);
        }
    }
    check(wcscmp(before[0], after[0]) == 0 && wcscmp(before[1], after[1]) == 0, "the setting is restored exactly");
}

/* run-detached <command>: started without a console, runs the command and
 * passes its output and exit code back. */
static int run_detached(void)
{
    const wchar_t *command = wcsstr(GetCommandLineW(), L"run-detached ") + wcslen(L"run-detached ");
    Result r;
    if (!launch(command, 0, NULL, &r, NULL))
        return 1;
    fputs(r.out, stdout);
    return (int)r.exit_code;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc >= 2 && wcscmp(argv[1], L"run-detached") == 0)
        return run_detached();
    if (argc < 2 || argc > 3 || (argc == 3 && wcscmp(argv[2], L"--console-host") != 0)) {
        fprintf(stderr, "usage: cli_test <folder with hushhush.exe and hush.exe> [--console-host]\n");
        return 2;
    }
    swprintf(cli, MAX_PATH, L"%ls\\hushhush.exe", argv[1]);
    make_sandbox(sandbox, L"hushhush-cli-test");
    swprintf(local, MAX_PATH, L"%ls\\local", sandbox);
    swprintf(claude_dir, MAX_PATH, L"%ls\\claude", sandbox);
    swprintf(settings, MAX_PATH, L"%ls\\settings.json", claude_dir);
    CreateDirectoryW(local, NULL);
    CreateDirectoryW(claude_dir, NULL);
    SetEnvironmentVariableW(L"LOCALAPPDATA", local);
    SetEnvironmentVariableW(L"CLAUDE_CONFIG_DIR", claude_dir);

    scenario_no_settings_file();
    scenario_untouched_settings();
    scenario_user_edits_after_install();
    scenario_install_twice();
    scenario_broken_settings();
    scenario_symbolic_link();
    scenario_damaged_state();
    if (argc == 3)
        scenario_console_host();

    remove_tree(sandbox);
    int failures = failure_count();
    printf("\n%d failure%s\n", failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}
