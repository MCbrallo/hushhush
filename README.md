# Hush Hush

While your agents are out partying, Hush Hush keeps the windows shut.

`0x08000000` for every agent.

https://github.com/user-attachments/assets/c2738ebe-0855-44a5-b087-2cd84b342056

Hush Hush stops terminal pop-ups on Windows. These are the console windows that flash on screen and take the keyboard focus while you type, when AI agents and other background programs run commands. Nothing keeps running in the background. When a window still appears, Hush Hush tells you which program opened it.

## Why windows appear

A program without a console of its own, such as a desktop app or an editor extension, gets a new console every time it starts a console program like `cmd`, `powershell`, `bash`, `git` or `node`, unless it passes the `CREATE_NO_WINDOW` flag (`0x08000000`). Windows shows that console as a window. With Windows Terminal as the default terminal it stays on screen for about 350 ms and takes the keyboard focus.

## How it works

`hush.exe` is a 52 KB program that Windows never gives a console. It is installed under the names of the console programs (`bash.exe`, `cmd.exe`, `powershell.exe`, `git.exe` and others) in `%LOCALAPPDATA%\hushhush\bin`. When an agent starts one of those names, the envelope starts the real program with `CREATE_NO_WINDOW` and passes its arguments, input, output and exit code through unchanged. When the caller already has a console, as in a terminal, the program shares it, so interactive use keeps working.

Nothing keeps running in the background, nothing is injected into other processes, and no administrator rights are needed. Ctrl+C still reaches the program. Every change is recorded and undone exactly by `hushhush uninstall`.

## Do you need it?

As of December 2026 the current agents start their commands hidden. Claude Code, the Claude desktop app, Cursor and Antigravity opened no window in any path we could test, and Codex fixed its windows in version 0.159.2. Windows still appear with older versions, after regressions, and from programs that leave the agent's process tree, such as `start`, `Start-Process` or updaters.

Run `hushhush doctor` while you work. If it finds no windows, you do not need the rest.

## Install

The quickest way is [winget](https://learn.microsoft.com/windows/package-manager/winget/).

```
winget install hushhush
```

The winget package is waiting for review. Until it is accepted, download `hushhush-0.1.0-windows-x64.zip` from the [releases page](https://github.com/MCbrallo/hushhush/releases), extract it and keep `hush.exe` and `hushhush.exe` in the same folder. Then run `hushhush install`.

The files are not signed, so Windows SmartScreen may show a warning the first time they run.

To build from source, use [Zig](https://ziglang.org/) 0.17 on Windows, Linux or macOS.

```
zig build
```

This produces `zig-out\bin\hush.exe` and `zig-out\bin\hushhush.exe`.

## Use

```
hushhush doctor [seconds]     watch for console windows and report what opened them
hushhush install              set up the envelopes and configure Claude Code
hushhush install --shells     also route Claude Code's bash and cmd through the envelope
hushhush install --console-host
                              make the classic console host the default terminal
hushhush status               show what is installed and how many launches were hidden today
hushhush uninstall            undo every change and remove Hush Hush's files
```

`doctor` prints one entry per source. A report looks like this.

```
1 console window appeared in 60 s.

  1 x cmd.exe < agent.exe < explorer.exe
      Windows Terminal, visible 352 ms on average, took the focus 1 time
```

`install` adds environment variables to the `env` block of Claude Code's `settings.json`, which the terminal, VS Code and the desktop app all read. Restart running agents afterwards. If you edit `settings.json` after installing, `uninstall` keeps your edits and puts back only the values Hush Hush replaced. A `settings.json` that is a symbolic link stays a link.

## Measurements

Windows 11 build 26300, Windows Terminal 1.25, Defender on.

| | Result |
|---|---|
| Console window from a launch without the flag | 356 ms visible under Windows Terminal, 30 to 130 ms under the classic console host, focus taken every time |
| Extra time per launch through the envelope | 19 ms idle, 23 to 35 ms while working |
| Eight programs started 5 times each without the flag | 45 windows directly, 0 through the envelopes |
| 3,000 random command lines with quotes, backslashes, shell characters and Unicode | 0 differences in arguments or exit codes |
| 20,000 launches in a row | none hung, none returned a wrong result |
| Claude Code session with 234 tool calls, with and without Hush Hush | same results, 0 windows in both |

Details and method are in [docs/measurements.md](docs/measurements.md). The design is explained in [docs/design.md](docs/design.md).

## Limits

Hush Hush only reaches programs that an agent starts by the names it controls. It cannot reach processes created through WMI, files opened through their file association, or work that desktop apps do internally. `doctor` still shows where those windows come from, so they can be reported to whoever can fix them.

## Tests

```
zig build tests
zig-out\bin\envelope_test.exe zig-out\bin\hush.exe
zig-out\bin\cli_test.exe zig-out\bin
zig-out\bin\doctor_test.exe zig-out\bin
```

The tests run in temporary folders and on a private desktop, and leave nothing behind.

## License

MIT
