/*
 * Claude Code integration. Claude Code in the terminal, in VS Code and in the
 * Claude desktop app reads the same settings.json, whose "env" block is
 * applied to every process it starts. Hush Hush adds its variables there and
 * records what it replaced, so uninstall can put back exactly what was there.
 */
#ifndef HUSHHUSH_CLAUDE_H
#define HUSHHUSH_CLAUDE_H

#include "envelopes.h"
#include "json.h"

/* shells: route Claude Code's bash and cmd through the envelope. */
int claude_install(Json *state, int shells, const Tool tools[TOOL_COUNT]);
int claude_uninstall(Json *state);
void claude_status(const Json *state);

#endif
