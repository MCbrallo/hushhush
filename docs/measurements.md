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
