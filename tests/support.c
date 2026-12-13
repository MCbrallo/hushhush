#include "support.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

static int failures;

void check(int ok, const char *name)
{
    printf("%s  %s\n", ok ? "pass" : "FAIL", name);
    fflush(stdout);
    if (!ok)
        failures++;
}

int failure_count(void)
{
    return failures;
}

static void read_all(HANDLE pipe, char *buffer, DWORD cap)
{
    DWORD total = 0, got;
    while (total + 1 < cap && ReadFile(pipe, buffer + total, cap - 1 - total, &got, NULL) && got > 0)
        total += got;
    buffer[total] = 0;
}

typedef struct {
    HANDLE pipe;
    char *buffer;
    DWORD cap;
} Reader;

static DWORD WINAPI read_in_background(void *arg)
{
    Reader *reader = arg;
    read_all(reader->pipe, reader->buffer, reader->cap);
    return 0;
}

int launch(const wchar_t *command, DWORD flags, const char *input, Result *result, PROCESS_INFORMATION *keep)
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

    static wchar_t mutable_command[32767];
    wcsncpy(mutable_command, command, 32766);
    mutable_command[32766] = 0;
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
        /* Both pipes are drained at once, so a program that fills one of
         * them while the other is being read does not block. */
        Reader errors = {err_read, result->err, sizeof result->err};
        HANDLE thread = CreateThread(NULL, 0, read_in_background, &errors, 0, NULL);
        read_all(out_read, result->out, sizeof result->out);
        if (thread) {
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
        } else {
            read_all(err_read, result->err, sizeof result->err);
        }
        WaitForSingleObject(child.hProcess, INFINITE);
        GetExitCodeProcess(child.hProcess, &result->exit_code);
        CloseHandle(child.hProcess);
        CloseHandle(child.hThread);
    }
    CloseHandle(out_read);
    CloseHandle(err_read);
    return 1;
}

long file_size(const wchar_t *path)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &data))
        return -1;
    return (long)data.nFileSizeLow;
}

void make_sandbox(wchar_t *out, const wchar_t *name)
{
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    swprintf(out, MAX_PATH, L"%ls%ls-%lu", temp, name, GetCurrentProcessId());
    CreateDirectoryW(out, NULL);
}
