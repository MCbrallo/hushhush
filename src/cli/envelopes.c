#include "envelopes.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const wchar_t *const tool_names[TOOL_COUNT] = {
    L"bash.exe", L"cmd.exe", L"powershell.exe", L"pwsh.exe", L"node.exe", L"git.exe", L"python.exe", L"gh.exe",
};

void envelope_path(wchar_t *out, const wchar_t *name)
{
    wchar_t bin[PATH_CAP];
    hushhush_dir(bin, L"bin");
    swprintf(out, PATH_CAP, L"%ls\\%ls", bin, name);
}

/* First match for name in PATH, skipping the envelope folder itself. */
static int search_path(const wchar_t *name, wchar_t *out)
{
    wchar_t bin[PATH_CAP], expanded[PATH_CAP];
    hushhush_dir(bin, L"bin");
    DWORD n = GetEnvironmentVariableW(L"PATH", NULL, 0);
    if (n == 0)
        return 0;
    wchar_t *path = malloc(n * sizeof *path);
    if (path == NULL)
        return 0;
    GetEnvironmentVariableW(L"PATH", path, n);

    int found = 0;
    wchar_t *context = NULL;
    for (wchar_t *dir = wcstok(path, L";", &context); dir && !found; dir = wcstok(NULL, L";", &context)) {
        if (!ExpandEnvironmentStringsW(dir, expanded, PATH_CAP))
            continue;
        size_t len = wcslen(expanded);
        while (len > 0 && expanded[len - 1] == L'\\')
            expanded[--len] = 0;
        if (len == 0 || _wcsicmp(expanded, bin) == 0)
            continue;
        swprintf(out, PATH_CAP, L"%ls\\%ls", expanded, name);
        found = file_exists(out);
    }
    free(path);
    return found;
}

/* Git for Windows puts git.exe in <root>\cmd and the console bash in
 * <root>\bin. git-bash.exe is a GUI launcher and must not be used. */
static int find_git_bash(wchar_t *out)
{
    wchar_t git[PATH_CAP];
    if (search_path(L"git.exe", git)) {
        wchar_t *last = wcsrchr(git, L'\\');
        if (last) {
            *last = 0;
            wchar_t *parent = wcsrchr(git, L'\\');
            if (parent && _wcsicmp(parent, L"\\cmd") == 0) {
                *parent = 0;
                swprintf(out, PATH_CAP, L"%ls\\bin\\bash.exe", git);
                if (file_exists(out))
                    return 1;
            }
        }
    }
    wchar_t program_files[PATH_CAP];
    if (GetEnvironmentVariableW(L"ProgramFiles", program_files, PATH_CAP)) {
        swprintf(out, PATH_CAP, L"%ls\\Git\\bin\\bash.exe", program_files);
        if (file_exists(out))
            return 1;
    }
    return 0;
}

static int find_in_system(const wchar_t *relative, wchar_t *out)
{
    wchar_t system[PATH_CAP];
    GetSystemDirectoryW(system, PATH_CAP);
    swprintf(out, PATH_CAP, L"%ls\\%ls", system, relative);
    return file_exists(out);
}

void find_tools(Tool tools[TOOL_COUNT])
{
    for (int i = 0; i < TOOL_COUNT; i++) {
        Tool *t = &tools[i];
        int found;
        t->name = tool_names[i];
        if (wcscmp(t->name, L"bash.exe") == 0)
            found = find_git_bash(t->target);
        else if (wcscmp(t->name, L"cmd.exe") == 0)
            found = find_in_system(L"cmd.exe", t->target);
        else if (wcscmp(t->name, L"powershell.exe") == 0)
            found = find_in_system(L"WindowsPowerShell\\v1.0\\powershell.exe", t->target);
        else
            found = search_path(t->name, t->target);
        if (!found)
            t->target[0] = 0;
    }
}

/* Puts a hard link to source, or a copy, at path. A file that is running
 * cannot be deleted, but it can be renamed out of the way. The next install
 * or uninstall removes it. */
static int place_file(const wchar_t *path, const wchar_t *source, int copy)
{
    if (file_exists(path) && !DeleteFileW(path)) {
        wchar_t aside[PATH_CAP];
        swprintf(aside, PATH_CAP, L"%ls.%lu.old", path, GetTickCount());
        if (!MoveFileExW(path, aside, 0))
            return 0;
    }
    return (!copy && CreateHardLinkW(path, source, NULL)) || CopyFileW(source, path, FALSE);
}

/* Files renamed aside by an earlier install while they were running. */
static void remove_files_set_aside(const wchar_t *bin)
{
    wchar_t pattern[PATH_CAP], path[PATH_CAP];
    WIN32_FIND_DATAW found;
    swprintf(pattern, PATH_CAP, L"%ls\\*.old", bin);
    HANDLE search = FindFirstFileW(pattern, &found);
    if (search == INVALID_HANDLE_VALUE)
        return;
    do {
        swprintf(path, PATH_CAP, L"%ls\\%ls", bin, found.cFileName);
        DeleteFileW(path);
    } while (FindNextFileW(search, &found));
    FindClose(search);
}

int install_envelopes(const Tool tools[TOOL_COUNT])
{
    wchar_t bin[PATH_CAP], counts[PATH_CAP], source[PATH_CAP], local_copy[PATH_CAP], link[PATH_CAP], targets[PATH_CAP];

    program_dir(source);
    wcscat(source, L"hush.exe");
    if (!file_exists(source)) {
        fwprintf(stderr, L"hush.exe is missing next to hushhush.exe (%ls)\n", source);
        return 0;
    }
    hushhush_dir(bin, L"bin");
    hushhush_dir(counts, L"counts");
    if (!make_dirs(bin) || !make_dirs(counts)) {
        fwprintf(stderr, L"cannot create %ls\n", bin);
        return 0;
    }

    remove_files_set_aside(bin);

    /* The links point at a copy inside the folder, so they keep working when
     * the downloaded files are moved, deleted or updated, and all links stay
     * on one volume. */
    swprintf(local_copy, PATH_CAP, L"%ls\\hush.exe", bin);
    if (_wcsicmp(source, local_copy) != 0 && !place_file(local_copy, source, 1)) {
        fwprintf(stderr, L"cannot copy hush.exe into %ls\n", bin);
        return 0;
    }

    size_t cap = TOOL_COUNT * (PATH_CAP * 3 + 64), used = 0;
    char *text = malloc(cap);
    if (text == NULL)
        return 0;
    text[0] = 0;
    for (int i = 0; i < TOOL_COUNT; i++) {
        envelope_path(link, tools[i].name);
        if (tools[i].target[0] == 0) {
            DeleteFileW(link);
            continue;
        }
        if (!place_file(link, local_copy, 0)) {
            fwprintf(stderr, L"cannot create %ls\n", link);
            free(text);
            return 0;
        }
        char *name = to_utf8(tools[i].name), *target = to_utf8(tools[i].target);
        used += (size_t)snprintf(text + used, cap - used, "%s=%s\r\n", name, target);
        free(name);
        free(target);
    }
    swprintf(targets, PATH_CAP, L"%ls\\targets.txt", bin);
    int ok = write_file(targets, text, used);
    free(text);
    if (!ok)
        fwprintf(stderr, L"cannot write %ls\n", targets);
    return ok;
}

int read_envelopes(Tool tools[TOOL_COUNT])
{
    wchar_t targets[PATH_CAP];
    char *text;
    size_t length;
    int count = 0;

    for (int i = 0; i < TOOL_COUNT; i++) {
        tools[i].name = tool_names[i];
        tools[i].target[0] = 0;
    }
    hushhush_dir(targets, L"bin\\targets.txt");
    if (read_file(targets, &text, &length) != 1)
        return 0;
    char *context = NULL;
    for (char *line = strtok_s(text, "\r\n", &context); line; line = strtok_s(NULL, "\r\n", &context)) {
        char *eq = strchr(line, '=');
        if (eq == NULL)
            continue;
        *eq = 0;
        wchar_t *name = to_wide(line), *target = to_wide(eq + 1);
        for (int i = 0; i < TOOL_COUNT; i++) {
            if (_wcsicmp(tools[i].name, name) == 0) {
                wcsncpy(tools[i].target, target, PATH_CAP - 1);
                tools[i].target[PATH_CAP - 1] = 0;
                count++;
            }
        }
        free(name);
        free(target);
    }
    free(text);
    return count;
}
