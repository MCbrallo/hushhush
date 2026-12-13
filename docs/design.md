# Design

This document explains how Hush Hush works and why it is built this way. The numbers come from measurements on a Windows 11 laptop (build 26300, Windows Terminal 1.25, Defender on). `docs/measurements.md` describes how they were taken.

## The problem

A process that has no console, such as a desktop app or an editor extension, gets a new console whenever it starts a console program (cmd, powershell, bash, node, git, python) without the `CREATE_NO_WINDOW` flag. Windows shows that console as a window. With Windows Terminal as the default terminal, which is the factory setting on Windows 11, the window stays visible for about 350 ms, takes the keyboard focus and adds 500 to 600 ms to the launch. With the classic console host it stays visible for 30 to 130 ms and also takes the focus.

## Principles

1. Nothing stays running. No service, no watcher, no tray icon.
2. Nothing is injected into other processes and no agent file is modified.
3. The window is never created. Hiding it after it appears is not an option.
4. Every change is backed up and can be undone.
5. No administrator rights.
6. Interactive programs keep working.
7. Usable by people who never open a terminal.

## The envelope

`hush.exe` is a small program that uses the GUI subsystem. Windows never creates a console for a GUI program, whatever flags its parent passes. It is installed as hard links named after console programs (`bash.exe`, `cmd.exe`, `git.exe`) in `%LOCALAPPDATA%\hushhush\bin`, and `targets.txt` in the same folder maps each name to the real program.

When started, the envelope does one of two things.

| Caller | Mode | What the program gets |
|---|---|---|
| has a console (a terminal, or an agent already running in a hidden console) | attached | the caller's console, as if started directly |
| has no console (a desktop app, an extension host, a detached worker) | hidden | its own console, created with `CREATE_NO_WINDOW` |

The decision uses `AttachConsole(ATTACH_PARENT_PROCESS)`. This keeps interactive programs working (principle 6) and costs nothing when the caller already hides its console.

In both modes the envelope passes the standard handles through unchanged, passes the command line byte for byte, puts the program in a job that is closed if the envelope is terminated, ignores Ctrl+C itself so the program can handle it, and exits with the program's exit code. A name with no target, a missing target or a target that points back into the envelope folder fails with exit code 9009 and a message on stderr.

### Why there is always an extra process

A running Windows process cannot replace itself with another program, so the envelope has to start the real program and wait for it. That extra process is the cost of Hush Hush.

| Measured | Time |
|---|---|
| empty native GUI program, start to exit | 12.4 ms |
| same program linked with the C runtime (UCRT) | 40 ms |
| envelope overhead over a direct `CREATE_NO_WINDOW` launch | 20 to 35 ms, depending on system load |
| saving over a launch that creates a console under Windows Terminal | 500 to 600 ms |

Loading the C runtime triples start-up time, so the envelope is written against the Win32 API only and links nothing but `kernel32.dll`. The command line tool, where start-up time does not matter, uses the C runtime normally.

### Counting

Each hidden launch appends one byte to `%LOCALAPPDATA%\hushhush\counts\YYYY-MM-DD.<agent>`. The file size is the count. Appending is atomic, so there is no lock and no read, and the cost is below measurement noise. The agent name comes from the `HUSHHUSH_AGENT` variable that `hushhush install` sets in each agent's configuration. Only dates and agent names are stored, never commands, arguments or paths. Attached launches are not counted because no window would have appeared.

## What Hush Hush cannot reach

Some windows come from processes that do not inherit an agent's environment, so no configuration can route them through the envelope.

| Source | Example |
|---|---|
| WMI process creation | `Invoke-CimMethod Win32_Process Create`, the new process is a child of `WmiPrvSE.exe` |
| File associations | `start file.sh` resolves through the registry, not through `PATH` |
| Background work inside desktop apps | git polling in Claude Desktop, PowerShell probes in Codex Desktop |

A global `PATH` change could reach some of these, but it would put a GUI program in front of every interactive terminal, and shells do not wait for GUI programs. `hushhush doctor` attributes these windows to their source so they can be reported upstream.

## Building

The project is C11 and builds with `zig build` from Windows, Linux or macOS. Zig provides the Windows headers, the linker and the cross compiler in one download, so there is no Visual Studio or MinGW dependency.
