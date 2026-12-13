/*
 * The envelope folder, %LOCALAPPDATA%\hushhush\bin: a copy of hush.exe, one
 * hard link to it per console program, and targets.txt mapping each link name
 * to the real program.
 */
#ifndef HUSHHUSH_ENVELOPES_H
#define HUSHHUSH_ENVELOPES_H

#include "files.h"

#define TOOL_COUNT 8

typedef struct {
    const wchar_t *name;      /* link name, such as L"bash.exe" */
    /* Real program, empty when not found. Neither executable declares long
     * path support, so Windows finds no file at a path of MAX_PATH characters
     * or more, and every target fits the MAX_PATH buffers of hush.exe. */
    wchar_t target[PATH_CAP];
} Tool;

/* Fills tools with every program Hush Hush knows and where it lives on this
 * machine. Programs that are not installed get an empty target. */
void find_tools(Tool tools[TOOL_COUNT]);

/* Creates the folder from hush.exe next to the running executable. Returns 1
 * on success and prints the reason otherwise. */
int install_envelopes(const Tool tools[TOOL_COUNT]);

/* Reads targets.txt back. Returns the number of entries found. */
int read_envelopes(Tool tools[TOOL_COUNT]);

/* Full path of the envelope for a program name, such as bash.exe. */
void envelope_path(wchar_t *out, const wchar_t *name);

#endif
