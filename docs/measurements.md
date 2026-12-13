# Measurements

Measurements behind the decisions in `design.md`, taken on 13 December 2026.

## Machine

Windows 11 Home build 26300, Windows Terminal 1.25.3131 as default terminal (factory setting), Windows PowerShell 5.1, Git 2.41, Node 24, Python 3.14, Defender real time protection on. Claude Code 2.1.318, Claude Desktop 19.9903.1, Codex Desktop 26.1209.

## Method

A window meter hooks `EVENT_OBJECT_SHOW`, `EVENT_OBJECT_HIDE`, `EVENT_OBJECT_DESTROY` and `EVENT_SYSTEM_FOREGROUND` and records every top level window: owner process, parent process, visible time and whether it took the foreground.

A launcher with no console starts each program the way a desktop agent does and waits for it. Most runs used a private Win32 desktop, so no window reached the user's screen. That only works with the classic console host as default terminal, because Windows Terminal opens its windows on the user's desktop regardless. The Windows Terminal rows were measured on the user's desktop with consent.

Times are medians. "Total" is from `CreateProcess` to process exit as seen by the launcher.

## Console window cost

105 launches per column for conhost, 9 for Windows Terminal.

| Program | No flags, Windows Terminal | No flags, conhost | `SW_HIDE` at creation | `CREATE_NO_WINDOW` |
|---|---|---|---|---|
| `cmd /d /c exit 0` | visible 356 ms, total 698 ms | visible 30 ms, total 113 ms | no window, 91 ms | no window, 55 ms |
| `bash -c true` | visible 353 ms, total 763 ms | visible 129 ms, total 209 ms | no window, 166 ms | no window, 93 ms |
| `python -c 0` | visible 347 ms, total 749 ms | visible 84 ms, total 161 ms | no window, 135 ms | no window, 105 ms |
| `node -e 0` | | visible 79 ms, total 159 ms | | no window, 102 ms |
| `git --version` | | visible 88 ms, total 163 ms | | no window, 96 ms |
| `gh --version` | | visible 167 ms, total 237 ms | | no window, 158 ms |
| `powershell -Command exit 0` | | visible 434 ms, total 560 ms | | no window, 412 ms |

Every visible window took the foreground. `SW_HIDE` set at creation with `STARTF_USESHOWWINDOW` was honoured by both hosts on this build. Older Windows Terminal versions did not honour it, which is what most public reports describe.

## Envelope cost

| Launch | Time |
|---|---|
| empty native GUI program, no C runtime | 12.4 ms |
| empty native GUI program, UCRT | 40 ms |
| envelope in hidden mode, over a direct `CREATE_NO_WINDOW` launch | 19 ms on an idle machine, 23 to 35 ms while the user was working |
| counter update | below noise, within plus or minus 3.5 ms |

The envelope produced no window in 105 launches whose parent passed no flags.

## Where windows come from today

A scripted Claude Code 2.1.318 session, started without a console, ran Bash, PowerShell, six kinds of hook, a stdio MCP server, a subagent and a background command. No window appeared, and a probe confirmed that every child was started with `CREATE_NO_WINDOW`. Windows did appear for processes that leave the agent's hidden console.

| Launch from inside a session | Result |
|---|---|
| `cmd /c start "" python ...` | new console window, 1116 ms, took the foreground |
| `cmd /c start "" script.bat` | new console window, 1112 ms, took the foreground |
| `Start-Process python` | Windows Terminal window, 399 ms, took the foreground |
| `Invoke-CimMethod Win32_Process Create` | Windows Terminal window, 1138 ms, took the foreground, parent `WmiPrvSE.exe` |
| `start script.sh` with no `.sh` association | "Open with" dialog |

## Tests of version 0.1.0

Run on the same machine. The scripts that drove the stress, equivalence and window tests live outside the repository. The test programs in `tests` were run again after the last change to the code.

| Test | Result |
|---|---|
| `envelope_test` | 15 of 15 checks pass, Ctrl+C included |
| `cli_test --console-host` | 37 checks pass. The symbolic link scenario was skipped because this machine does not allow unprivileged symbolic links |
| `doctor_test` | 5 of 5 checks pass |
| 3,000 random command lines (quotes, backslashes, tabs, `^ & \| < > %`, accents, CJK, emoji, empty arguments) and 9 exit codes up to `0xFFFFFFFF`, through the envelope and directly | 0 differences in arguments or exit code |
| 200 transfers of up to 4 MB of binary data through stdin and stdout | 0 differences |
| Command line length | 32,766 characters arrive whole, 32,767 exit 9009 with a message |
| 20,000 launches in a row, half of them echoing up to 300 KB | none took longer than 20 s, none returned a wrong exit code or output |
| Each installed envelope next to the program it stands for (bash, cmd, Windows PowerShell, PowerShell 7, node, git, python, gh), from a terminal and from a process without a console | same output and exit code for all eight |
| The same eight programs started 5 times each without flags from a process without a console | 45 windows directly, 0 through the envelopes |
| Scripted Claude Code session with 234 tool calls and hooks on every call, once without Hush Hush and once after `hushhush install --shells` | 0 console windows in both. 227 results identical, the other 7 differ only in agent and background task ids or in one step shifted by a background task notification. 336 s without, 353 s with |
| Same session with the PowerShell tool enabled, 60 tool calls | 0 console windows in both. 57 results identical, the other 3 for the same reasons. 198 hidden launches counted, about 3 per tool call |
| Claude Code 2.1.345, the version the Claude desktop app 19.9903 downloads, started the way the app starts it (from a process without a console, `windowsHide`, piped stdio), 79 tool calls with Bash, PowerShell, hooks, subagents and a background command | 0 console windows without Hush Hush and 0 with it. 77 results identical, the other 2 differ only in ids. With a console to share, every envelope ran in attached mode, so none was counted |
| Antigravity 1.23.2 and Cursor 3.33.34 started on a private desktop with two MCP servers, one a program (`node`) and one a `.cmd` script, which is how `npx` servers run | both servers started in both editors, 0 console windows |
| `hushhush uninstall` after each install | settings file back to its original state, `%LOCALAPPDATA%\hushhush` removed, default terminal unchanged |

PowerShell 7 installed from the Microsoft Store does not follow the default terminal setting or the desktop it is started on. Started without flags from a process without a console, it opened a Windows Terminal window on the user's desktop every time, also with the classic console host selected and from a private desktop. Started through the envelope, it opened none.

Cursor's agent starts its PowerShell with `windowsHide` set, according to its code, and finds `pwsh` or `powershell` through `PATH`. Its agent could not be run without signing in.

One launch in an earlier run of the random command line test stayed blocked until it was stopped by hand. That run had no timeout, so the state of the processes was not recorded. It did not happen again in the 26,400 launches that followed, which record any launch that takes longer than 20 seconds.
