#include "claude.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STATE_KEY "claude-code"

/* settings.json, or the file it links to when it is a symbolic link, as
 * with dotfile managers. Writing through the link keeps the link. */
static void settings_path(wchar_t *out)
{
    wchar_t dir[PATH_CAP], path[PATH_CAP];
    DWORD n = GetEnvironmentVariableW(L"CLAUDE_CONFIG_DIR", dir, PATH_CAP);
    if (n == 0 || n >= PATH_CAP) {
        GetEnvironmentVariableW(L"USERPROFILE", dir, PATH_CAP);
        wcscat(dir, L"\\.claude");
    }
    swprintf(path, PATH_CAP, L"%ls\\settings.json", dir);
    final_path(path, out);
}

static void backup_path(wchar_t *out, const wchar_t *which)
{
    wchar_t name[64];
    swprintf(name, 64, L"backup\\claude-settings.%ls.json", which);
    hushhush_dir(out, name);
}

/* The variables Hush Hush sets, as UTF-8 name and value pairs. */
typedef struct {
    const char *name;
    char *value;
} Setting;

static int wanted_settings(Setting out[3], int shells, const Tool tools[TOOL_COUNT])
{
    wchar_t path[PATH_CAP];
    int n = 0;
    out[n].name = "HUSHHUSH_AGENT";
    out[n++].value = _strdup("claude-code");
    if (!shells)
        return n;
    for (int i = 0; i < TOOL_COUNT; i++) {
        int bash = wcscmp(tools[i].name, L"bash.exe") == 0, cmd = wcscmp(tools[i].name, L"cmd.exe") == 0;
        if ((!bash && !cmd) || tools[i].target[0] == 0)
            continue;
        envelope_path(path, tools[i].name);
        out[n].name = bash ? "CLAUDE_CODE_GIT_BASH_PATH" : "COMSPEC";
        out[n++].value = to_utf8(path);
    }
    return n;
}

/* Reads settings.json. Returns 1 with a parsed object, 0 when the file does
 * not exist (root is a new empty object), -1 when it cannot be used. */
static int load_settings(const wchar_t *path, Json **root, char **raw, size_t *raw_length)
{
    char error[128];
    int found = read_file(path, raw, raw_length);
    if (found < 0) {
        fwprintf(stderr, L"cannot read %ls\n", path);
        return -1;
    }
    if (found == 0) {
        *root = json_new_object();
        return 0;
    }
    *root = json_parse(*raw, *raw_length, error, sizeof error);
    if (*root == NULL || (*root)->type != JSON_OBJECT) {
        fwprintf(stderr, L"%ls is not a JSON object (%hs); it was left unchanged\n", path,
                 *root ? "top level is not an object" : error);
        json_free(*root);
        free(*raw);
        return -1;
    }
    return 1;
}

/* Backs up the original file, keeps a copy of the new one (uninstall compares
 * against it) and writes the new settings. Nothing is left behind on failure. */
static int save_files(const wchar_t *path, int existed, const char *raw, size_t raw_length, const char *text)
{
    wchar_t backup_dir[PATH_CAP], original[PATH_CAP], installed[PATH_CAP], folder[PATH_CAP];

    hushhush_dir(backup_dir, L"backup");
    backup_path(original, L"original");
    backup_path(installed, L"installed");
    wcscpy(folder, path);
    *wcsrchr(folder, L'\\') = 0;

    const wchar_t *failed = NULL;
    if (!make_dirs(backup_dir))
        failed = backup_dir;
    else if (existed && !write_file(original, raw, raw_length))
        failed = original;
    else if (!make_dirs(folder))
        failed = folder;
    else if (!write_file(installed, text, strlen(text)))
        failed = installed;
    else if (!write_file(path, text, strlen(text)))
        failed = path;
    if (failed == NULL)
        return 1;
    fwprintf(stderr, L"cannot write %ls\n", failed);
    DeleteFileW(installed);
    DeleteFileW(original);
    return 0;
}

/* state.json is written by Hush Hush, but it is a plain file that can be
 * edited or damaged, so a record is checked before it is used. */
static int is_boolean(const Json *value)
{
    return value && (value->type == JSON_TRUE || value->type == JSON_FALSE);
}

static int valid_record(const Json *entry)
{
    const Json *previous = json_get(entry, "previous");
    return json_get_string(entry, "settings") && is_boolean(json_get(entry, "existed")) &&
           is_boolean(json_get(entry, "env_existed")) && previous && previous->type == JSON_OBJECT;
}

/* Puts back the values recorded at install time, keeping every other change
 * the user made since then. */
static int revert_keys(const wchar_t *path, const Json *entry)
{
    Json *root;
    char *raw = NULL;
    size_t raw_length;
    if (load_settings(path, &root, &raw, &raw_length) < 0)
        return 0;
    Json *env = json_get(root, "env");
    if (env && env->type == JSON_OBJECT) {
        for (const Json *key = json_get(entry, "previous")->child; key; key = key->next) {
            if (key->type == JSON_STRING)
                json_set_string(env, key->key, key->text);
            else
                json_remove(env, key->key);
        }
        if (json_get(entry, "env_existed")->type == JSON_FALSE && json_is_empty(env))
            json_remove(root, "env");
    }
    char *text = json_write(root);
    int ok = write_file(path, text, strlen(text));
    if (!ok)
        fwprintf(stderr, L"cannot write %ls\n", path);
    free(text);
    free(raw);
    json_free(root);
    return ok;
}

/* Nothing changed since install: put back the original bytes, or remove the
 * file if Hush Hush created it. */
static int restore_original(const wchar_t *path, int existed, const wchar_t *original)
{
    char *data;
    size_t length;
    if (!existed)
        return DeleteFileW(path);
    if (read_file(original, &data, &length) != 1)
        return 0;
    int ok = write_file(path, data, length);
    free(data);
    return ok;
}

/* Puts back what claude_install changed and forgets the record. Reports
 * failures; success is reported by the caller. */
static int undo(Json *state)
{
    Json *entry = json_get(state, STATE_KEY);
    wchar_t original[PATH_CAP], installed[PATH_CAP];
    if (entry == NULL)
        return 1;
    if (!valid_record(entry)) {
        fwprintf(stderr, L"the Claude Code record in state.json is damaged; nothing was changed\n");
        return 0;
    }

    wchar_t *path = to_wide(json_get_string(entry, "settings"));
    int existed = json_get(entry, "existed")->type == JSON_TRUE;
    backup_path(original, L"original");
    backup_path(installed, L"installed");

    int ok;
    if (!file_exists(path)) {
        ok = 1;
    } else if (same_contents(path, installed)) {
        ok = restore_original(path, existed, original);
    } else {
        ok = revert_keys(path, entry);
    }

    if (ok) {
        DeleteFileW(original);
        DeleteFileW(installed);
        json_remove(state, STATE_KEY);
    } else {
        fwprintf(stderr, L"could not restore %ls; the backup is kept in %ls\n", path, original);
    }
    free(path);
    return ok;
}

int claude_uninstall(Json *state)
{
    Json *entry = json_get(state, STATE_KEY);
    if (entry == NULL || !valid_record(entry))
        return undo(state);
    wchar_t *path = to_wide(json_get_string(entry, "settings"));
    int ok = undo(state);
    if (ok)
        wprintf(L"Claude Code        restored %ls\n", path);
    free(path);
    return ok;
}

int claude_install(Json *state, int shells, const Tool tools[TOOL_COUNT])
{
    wchar_t path[PATH_CAP];
    Json *root;
    char *raw = NULL;
    size_t raw_length = 0;
    Setting settings[3];

    /* Installing again starts from the user's own file, so there is only
     * ever one backup and one record of replaced values. */
    if (!undo(state))
        return 0;

    settings_path(path);
    int existed = load_settings(path, &root, &raw, &raw_length);
    if (existed < 0)
        return 0;
    int env_existed = json_get(root, "env") != NULL;
    Json *env = json_get_or_add_object(root, "env");
    if (env == NULL) {
        fwprintf(stderr, L"\"env\" in %ls is not an object; it was left unchanged\n", path);
        json_free(root);
        free(raw);
        return 0;
    }

    Json *record = json_new_object(), *previous = json_new_object();
    char *path_utf8 = to_utf8(path);
    json_set_string(record, "settings", path_utf8);
    json_set_literal(record, "existed", existed ? JSON_TRUE : JSON_FALSE);
    json_set_literal(record, "env_existed", env_existed ? JSON_TRUE : JSON_FALSE);
    free(path_utf8);

    int count = wanted_settings(settings, shells, tools), ok = 1;
    for (int i = 0; i < count; i++) {
        Json *old = json_get(env, settings[i].name);
        if (old && old->type != JSON_STRING) {
            fwprintf(stderr, L"env.%hs in %ls is not a string; it was left unchanged\n", settings[i].name, path);
            ok = 0;
        } else if (old) {
            json_set_string(previous, settings[i].name, old->text);
        } else {
            json_set_literal(previous, settings[i].name, JSON_NULL);
        }
        json_set_string(env, settings[i].name, settings[i].value);
    }

    char *text = json_write(root);
    if (ok)
        ok = save_files(path, existed, raw, raw_length, text);

    json_put(record, "previous", previous);
    if (ok) {
        json_put(state, STATE_KEY, record);
        wprintf(L"Claude Code        %ls\n", path);
        for (int i = 0; i < count; i++)
            wprintf(L"                   env.%hs = %hs\n", settings[i].name, settings[i].value);
    } else {
        json_free(record);
    }
    for (int i = 0; i < count; i++)
        free(settings[i].value);
    json_free(root);
    free(text);
    free(raw);
    return ok;
}

void claude_status(const Json *state)
{
    const Json *entry = json_get(state, STATE_KEY);
    if (entry == NULL) {
        wprintf(L"Claude Code        not configured\n");
        return;
    }
    if (!valid_record(entry)) {
        wprintf(L"Claude Code        record in state.json is damaged\n");
        return;
    }
    wchar_t *path = to_wide(json_get_string(entry, "settings"));
    Json *root;
    char *raw = NULL;
    size_t raw_length;
    wprintf(L"Claude Code        %ls\n", path);
    if (load_settings(path, &root, &raw, &raw_length) >= 0) {
        Json *env = json_get(root, "env");
        for (const Json *key = json_get(entry, "previous")->child; key; key = key->next) {
            const char *value = json_get_string(env, key->key);
            wprintf(L"                   env.%hs = %hs\n", key->key, value ? value : "(missing, run hushhush install)");
        }
        json_free(root);
        free(raw);
    }
    free(path);
}
