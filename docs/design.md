# Design

This document explains how Hush Hush works and why it is built this way. The numbers come from measurements on a Windows 11 laptop (build 26300, Windows Terminal 1.25, Defender on). `docs/measurements.md` describes how they were taken.

## The problem

A process that has no console, such as a desktop app or an editor extension, gets a new console whenever it starts a console program (cmd, powershell, bash, node, git, python) without the `CREATE_NO_WINDOW` flag. Windows shows that console as a window. With Windows Terminal as the default terminal, which is the factory setting on Windows 11, the window stays visible for about 350 ms, takes the keyboard focus and adds 500 to 600 ms to the launch. With the classic console host it stays visible for 30 to 130 ms and also takes the focus.

## Principles

1. Nothing stays running. No service, no watcher, no tray icon.
2. Nothing is injected into other processes and no program is modified. The only changes are documented settings, such as the `env` block of Claude Code's `settings.json`.
3. The window is never created. Hiding it after it appears is not an option.
4. Every change is backed up and can be undone.
5. No administrator rights.
6. Interactive programs keep working, Ctrl+C included.

## The envelope

`hush.exe` is a small program that uses the GUI subsystem. Windows never creates a console for a GUI program, whatever flags its parent passes. It is installed as hard links named after console programs (`bash.exe`, `cmd.exe`, `git.exe`) in `%LOCALAPPDATA%\hushhush\bin`, and `targets.txt` in the same folder maps each name to the real program.

When started, the envelope does one of two things.

| Caller | Mode | What the program gets |
|---|---|---|
| has a console (a terminal, or an agent already running in a hidden console) | attached | the caller's console, as if started directly |
| has no console (a desktop app, an extension host, a detached worker) | hidden | its own console, created with `CREATE_NO_WINDOW` |

The decision uses `AttachConsole(ATTACH_PARENT_PROCESS)`. This keeps interactive programs working (principle 6) and costs nothing when the caller already hides its console.

In both modes the envelope passes the standard handles through unchanged, passes the command line byte for byte, puts the program in a job that is closed if the envelope is terminated, leaves Ctrl+C to the program, and exits with the program's exit code. The envelope handles Ctrl+C with a handler that does nothing instead of the usual `SetConsoleCtrlHandler(NULL, TRUE)`, because that flag is inherited and the program would ignore Ctrl+C too. A name with no target, a missing target or a target that points back into the envelope folder fails with exit code 9009 and a message on stderr.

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

Each hidden launch appends one byte to `%LOCALAPPDATA%\hushhush\counts\YYYY-MM-DD.<agent>`. The file size is the count. Appending is atomic, so there is no lock and no read, and the cost is below measurement noise. The agent name comes from the `HUSHHUSH_AGENT` variable that `hushhush install` sets in Claude Code's configuration. Launches without it are counted as `other`. Only dates and agent names are stored, never commands, arguments or paths. Attached launches are not counted because no window would have appeared. A hidden launch is counted even when the caller would have hidden it anyway, because the envelope cannot see the flags its caller passed, so `hushhush status` reports hidden launches rather than prevented windows.

## The command line tool

`hushhush install` creates the envelope folder for every known console program found on the machine (Git Bash, cmd, Windows PowerShell, PowerShell 7, Node, Git, Python, GitHub CLI) and then configures the agents.

Claude Code reads one `settings.json` in the terminal, in VS Code and in the Claude desktop app, and applies its `env` block to every process it starts. Hush Hush always adds `HUSHHUSH_AGENT`. With `--shells` it also sets `CLAUDE_CODE_GIT_BASH_PATH` and `COMSPEC` to the envelopes, so Claude Code's bash and cmd launches go through them. Claude Code 2.1.318 and the 2.1.345 that the Claude desktop app runs already hide those launches themselves, and wrapping them adds 20 to 35 ms each, so `--shells` is off by default. It is there for versions that do not hide them.

`--console-host` switches the default terminal to the classic console host, for windows that still appear from sources Hush Hush cannot reach. Programs installed from the Microsoft Store, such as PowerShell 7, ignore that setting and still open Windows Terminal. Only the envelope keeps their window from appearing.

Every change is recorded in `%LOCALAPPDATA%\hushhush\state.json`, with the settings file, whether it existed, and the previous value of each variable. When `settings.json` is a symbolic link, the file it points to is changed and the link is kept. A copy of the original file and of the file as installed is kept in `backup`. `hushhush uninstall` compares the current file with the installed copy. If nothing changed, it restores the original bytes, or deletes the file if Hush Hush created it. If the user edited the file since, it puts back only the recorded variables and keeps every other change. Installing again first undoes the previous install, so there is only ever one backup.

## Finding where windows come from

`hushhush doctor [seconds]` watches the desktop for 60 seconds by default and then lists every console window that appeared, with the program it belongs to, the processes that started it, how long it was visible and whether it took the focus. Windows Terminal windows belong to `WindowsTerminal.exe`, so doctor names the program from the invisible pseudo console window that the program owns, which appears about 300 ms later. The hooks are `SetWinEventHook` callbacks that exist only while the command runs. A report looks like this.

```
1 console window appeared in 60 s.

  1 x cmd.exe < agent.exe < explorer.exe
      Windows Terminal, visible 352 ms on average, took the focus 1 time
```

The test runs on a private desktop and uses windows with the class names of the console host, Windows Terminal and a pseudo console, so no real window is needed.

## What Hush Hush cannot reach

Some windows come from processes that do not inherit an agent's environment, so no configuration can route them through the envelope.

| Source | Example |
|---|---|
| WMI process creation | `Invoke-CimMethod Win32_Process Create`, the new process is a child of `WmiPrvSE.exe` |
| File associations | `start file.sh` resolves through the registry, not through `PATH` |
| Background work inside desktop apps | git polling or PowerShell probes that the app runs itself |

A global `PATH` change could reach some of these, but it would put a GUI program in front of every interactive terminal, and shells do not wait for GUI programs. `hushhush doctor` attributes these windows to their source so they can be reported upstream.

## Building

The project is C11 and builds with `zig build` from Windows, Linux or macOS. Zig provides the Windows headers, the linker and the cross compiler in one download, so there is no Visual Studio or MinGW dependency.
