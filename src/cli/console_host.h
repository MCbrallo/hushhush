/*
 * Optional system setting: make the classic console host the default terminal
 * instead of Windows Terminal. A console window that still appears is then
 * visible for tens of milliseconds instead of about 350 ms. New console
 * windows lose Windows Terminal tabs and features. The previous values are
 * recorded and restored on uninstall.
 */
#ifndef HUSHHUSH_CONSOLE_HOST_H
#define HUSHHUSH_CONSOLE_HOST_H

#include "json.h"

int console_host_install(Json *state);
int console_host_uninstall(Json *state);
void console_host_status(const Json *state);

#endif
