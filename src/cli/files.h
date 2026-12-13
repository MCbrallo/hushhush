/* File, path and text helpers shared by the commands. */
#ifndef HUSHHUSH_FILES_H
#define HUSHHUSH_FILES_H

#include <stddef.h>
#include <wchar.h>

#define PATH_CAP 1024

/* Heap conversions between UTF-8 and UTF-16. */
char *to_utf8(const wchar_t *text);
wchar_t *to_wide(const char *text);

/* Reads a whole file. Returns 1 when read, 0 when it does not exist, -1 on
 * any other error. The data is followed by a zero byte. */
int read_file(const wchar_t *path, char **data, size_t *length);

/* Writes through a temporary file and a rename, so readers never see a
 * partly written file. Returns 1 on success. */
int write_file(const wchar_t *path, const char *data, size_t length);

int file_exists(const wchar_t *path);
int same_contents(const wchar_t *a, const wchar_t *b);

/* Creates a folder and any missing parents. Returns 1 on success. */
int make_dirs(const wchar_t *path);

/* Deletes a folder with everything in it. Links to other folders are
 * removed without following them. Returns 1 when nothing is left. */
int remove_tree(const wchar_t *path);

/* The file a path finally refers to, after symbolic links, or the path
 * itself when it does not exist. */
void final_path(const wchar_t *path, wchar_t *out);

/* %LOCALAPPDATA%\hushhush, followed by an optional sub path. */
void hushhush_dir(wchar_t *out, const wchar_t *sub);

/* Folder of the running executable, with a trailing backslash. When the
 * executable was started through a symbolic link, as package managers do,
 * this is the folder of the real file. */
void program_dir(wchar_t *out);

#endif
