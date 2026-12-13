/* Helpers shared by the test programs. */
#ifndef HUSHHUSH_TEST_SUPPORT_H
#define HUSHHUSH_TEST_SUPPORT_H

#include <windows.h>

typedef struct {
    DWORD exit_code;
    char out[16384];
    char err[4096];
} Result;

/* Prints one result line and counts failures. */
void check(int ok, const char *name);
int failure_count(void);

/* Starts command with pipes for stdin, stdout and stderr. Without keep it
 * waits for the process; with keep it reads the first output only and hands
 * the running process back. */
int launch(const wchar_t *command, DWORD flags, const char *input, Result *result, PROCESS_INFORMATION *keep);

/* Size of a file in bytes, or -1 when it does not exist. */
long file_size(const wchar_t *path);

/* A fresh folder under %TEMP% named after the test and the process id. */
void make_sandbox(wchar_t *out, const wchar_t *name);

#endif
