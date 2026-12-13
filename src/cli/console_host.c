#include "console_host.h"
#include "files.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#define STATE_KEY "console-host"
#define STARTUP_KEY L"Console\\%%Startup"
#define CONHOST_ID L"{B23D10C0-E52E-411E-9D5B-C09FDF709C7D}"

static const wchar_t *const value_names[] = {L"DelegationConsole", L"DelegationTerminal"};

/* Returns 1 and fills out when the value exists, 0 when it does not. */
static int read_value(HKEY key, const wchar_t *name, wchar_t *out, DWORD cap)
{
    DWORD type, size = cap * sizeof *out;
    if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)out, &size) != ERROR_SUCCESS || type != REG_SZ)
        return 0;
    out[cap - 1] = 0;
    return 1;
}

static int write_value(HKEY key, const wchar_t *name, const wchar_t *value)
{
    DWORD size = (DWORD)((wcslen(value) + 1) * sizeof *value);
    return RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value, size) == ERROR_SUCCESS;
}

/* Puts back the recorded values and forgets the record. Reports failures;
 * success is reported by the caller. */
static int undo(Json *state)
{
    Json *record = json_get(state, STATE_KEY);
    HKEY key;
    if (record == NULL)
        return 1;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, STARTUP_KEY, 0, KEY_WRITE, &key) != ERROR_SUCCESS) {
        fwprintf(stderr, L"cannot open the default terminal setting\n");
        return 0;
    }
    int ok = 1;
    for (int i = 0; i < 2; i++) {
        char *name = to_utf8(value_names[i]);
        const char *previous = json_get_string(record, name);
        if (previous) {
            wchar_t *value = to_wide(previous);
            ok &= write_value(key, value_names[i], value);
            free(value);
        } else {
            LSTATUS result = RegDeleteValueW(key, value_names[i]);
            ok &= result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
        }
        free(name);
    }
    RegCloseKey(key);
    if (!ok) {
        fwprintf(stderr, L"cannot restore the default terminal setting\n");
        return 0;
    }
    json_remove(state, STATE_KEY);
    return 1;
}

int console_host_uninstall(Json *state)
{
    int recorded = json_get(state, STATE_KEY) != NULL;
    int ok = undo(state);
    if (ok && recorded)
        wprintf(L"Default terminal   restored\n");
    return ok;
}

int console_host_install(Json *state)
{
    HKEY key;
    wchar_t current[64];

    if (!undo(state))
        return 0;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, STARTUP_KEY, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, NULL) != ERROR_SUCCESS) {
        fwprintf(stderr, L"cannot open the default terminal setting\n");
        return 0;
    }
    Json *record = json_get_or_add_object(state, STATE_KEY);
    int ok = 1;
    for (int i = 0; i < 2 && ok; i++) {
        char *name = to_utf8(value_names[i]);
        if (read_value(key, value_names[i], current, 64)) {
            char *value = to_utf8(current);
            json_set_string(record, name, value);
            free(value);
        } else {
            json_set_literal(record, name, JSON_NULL);
        }
        free(name);
        ok = write_value(key, value_names[i], CONHOST_ID);
    }
    RegCloseKey(key);
    if (!ok) {
        fwprintf(stderr, L"cannot change the default terminal setting\n");
        undo(state);
        return 0;
    }
    wprintf(L"Default terminal   Windows Console Host\n");
    return 1;
}

void console_host_status(const Json *state)
{
    HKEY key;
    wchar_t current[64] = L"";
    int set = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, STARTUP_KEY, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        set = read_value(key, L"DelegationConsole", current, 64);
        RegCloseKey(key);
    }
    const wchar_t *host = L"chosen by Windows (Windows Terminal when installed)";
    if (set && _wcsicmp(current, CONHOST_ID) == 0)
        host = L"Windows Console Host";
    else if (set && wcscmp(current, L"{00000000-0000-0000-0000-000000000000}") != 0)
        host = current;
    wprintf(L"Default terminal   %ls%ls\n", host, json_get(state, STATE_KEY) ? L" (set by Hush Hush)" : L"");
}
