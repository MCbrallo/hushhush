#include "files.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *checked(void *p)
{
    if (p == NULL) {
        fwprintf(stderr, L"out of memory\n");
        exit(1);
    }
    return p;
}

char *to_utf8(const wchar_t *text)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    char *out = checked(malloc((size_t)n));
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out, n, NULL, NULL);
    return out;
}

wchar_t *to_wide(const char *text)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    wchar_t *out = checked(malloc((size_t)n * sizeof *out));
    MultiByteToWideChar(CP_UTF8, 0, text, -1, out, n);
    return out;
}

int read_file(const wchar_t *path, char **data, size_t *length)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        return (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) ? 0 : -1;
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file, &size) || size.QuadPart > 64 * 1024 * 1024) {
        CloseHandle(file);
        return -1;
    }
    char *buffer = checked(malloc((size_t)size.QuadPart + 1));
    DWORD got = 0;
    BOOL ok = ReadFile(file, buffer, (DWORD)size.QuadPart, &got, NULL);
    CloseHandle(file);
    if (!ok || got != (DWORD)size.QuadPart) {
        free(buffer);
        return -1;
    }
    buffer[got] = 0;
    *data = buffer;
    *length = got;
    return 1;
}

int write_file(const wchar_t *path, const char *data, size_t length)
{
    wchar_t temp[PATH_CAP];
    if (swprintf(temp, PATH_CAP, L"%ls.hushhush-new", path) < 0)
        return 0;
    HANDLE file = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return 0;
    DWORD written = 0;
    BOOL ok = WriteFile(file, data, (DWORD)length, &written, NULL) && written == length && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok || !MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp);
        return 0;
    }
    return 1;
}

int file_exists(const wchar_t *path)
{
    DWORD attributes = GetFileAttributesW(path);
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

int same_contents(const wchar_t *a, const wchar_t *b)
{
    char *x, *y;
    size_t nx, ny;
    if (read_file(a, &x, &nx) != 1)
        return 0;
    if (read_file(b, &y, &ny) != 1) {
        free(x);
        return 0;
    }
    int same = nx == ny && memcmp(x, y, nx) == 0;
    free(x);
    free(y);
    return same;
}

int make_dirs(const wchar_t *path)
{
    wchar_t partial[PATH_CAP];
    size_t n = wcslen(path);
    if (n >= PATH_CAP)
        return 0;
    /* Parents that cannot be created, such as a drive root or a network
     * share, either exist already or make the check at the end fail. */
    for (size_t i = 1; i <= n; i++) {
        if (path[i] == L'\\' || path[i] == 0) {
            wmemcpy(partial, path, i);
            partial[i] = 0;
            CreateDirectoryW(partial, NULL);
        }
    }
    DWORD attributes = GetFileAttributesW(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

int remove_tree(const wchar_t *path)
{
    wchar_t pattern[PATH_CAP], child[PATH_CAP];
    WIN32_FIND_DATAW found;

    swprintf(pattern, PATH_CAP, L"%ls\\*", path);
    HANDLE search = FindFirstFileW(pattern, &found);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(found.cFileName, L".") == 0 || wcscmp(found.cFileName, L"..") == 0)
                continue;
            swprintf(child, PATH_CAP, L"%ls\\%ls", path, found.cFileName);
            DWORD attributes = found.dwFileAttributes;
            if ((attributes & FILE_ATTRIBUTE_DIRECTORY) && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                remove_tree(child);
            else if (attributes & FILE_ATTRIBUTE_DIRECTORY)
                RemoveDirectoryW(child); /* a link to a folder: remove the link, not what it points to */
            else
                DeleteFileW(child);
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
    return RemoveDirectoryW(path) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

void final_path(const wchar_t *path, wchar_t *out)
{
    wchar_t resolved[PATH_CAP];

    swprintf(out, PATH_CAP, L"%ls", path);
    HANDLE file = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD n = GetFinalPathNameByHandleW(file, resolved, PATH_CAP, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(file);
    if (n == 0 || n >= PATH_CAP)
        return;
    if (wcsncmp(resolved, L"\\\\?\\UNC\\", 8) == 0)
        swprintf(out, PATH_CAP, L"\\\\%ls", resolved + 8);
    else
        swprintf(out, PATH_CAP, L"%ls", wcsncmp(resolved, L"\\\\?\\", 4) == 0 ? resolved + 4 : resolved);
}

void hushhush_dir(wchar_t *out, const wchar_t *sub)
{
    wchar_t base[PATH_CAP];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, PATH_CAP);
    if (n == 0 || n >= PATH_CAP) {
        fwprintf(stderr, L"LOCALAPPDATA is not set\n");
        exit(1);
    }
    swprintf(out, PATH_CAP, sub && *sub ? L"%ls\\hushhush\\%ls" : L"%ls\\hushhush", base, sub);
}

void program_dir(wchar_t *out)
{
    wchar_t self[PATH_CAP];
    GetModuleFileNameW(NULL, self, PATH_CAP);
    final_path(self, out);
    size_t n = wcslen(out);
    while (n > 0 && out[n - 1] != L'\\')
        n--;
    out[n] = 0;
}
