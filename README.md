# TinyShell

[![CI](https://github.com/thanasisbizos/tinyshell-linux-shell/actions/workflows/ci.yml/badge.svg)](https://github.com/thanasisbizos/tinyshell-linux-shell/actions/workflows/ci.yml)

A small Unix shell for Linux, written in C on top of plain POSIX calls. It has
pipelines, redirection and real job control, in under 900 lines split into four
files. It is meant for reading: if you are learning how `fork`, `pipe`, process
groups and terminal signals fit together, you can read all of it in one sitting.

```
TinyShell> ls -l | grep ".c" | wc -l > count.txt
TinyShell> sleep 100
^Z
[1]+ Stopped  sleep 100
TinyShell> bg %1
[1]+ sleep 100 &
TinyShell> jobs
[1] 12345 Running  sleep 100
TinyShell> fg %1
sleep 100
^C
TinyShell>
```

## Build and run

You need a C compiler and `make`. The tests also need Python 3.9 or newer.

```sh
git clone https://github.com/thanasisbizos/tinyshell-linux-shell.git
cd tinyshell-linux-shell
make
./build/tinyshell
```

`./build/tinyshell -c "ls | wc -l"` runs commands from a string, and
`./build/tinyshell < script` reads them from a file. `make install` copies the
binary to `/usr/local/bin` (change it with `PREFIX`).

## What it supports

| Feature | Syntax |
| --- | --- |
| Pipelines of any length | `a \| b \| c` |
| Redirection | `< in`, `> out`, `>> out`, `2> err` |
| Background jobs | `command &` |
| Job control | `jobs`, `fg [%N]`, `bg [%N]`, Ctrl-C, Ctrl-Z |
| Quoting | `'single'`, `"double"`, `\x` |
| Exit status of the last command | `$?` |
| Other builtins | `cd [dir]`, `cd -`, `exit [n]`, `help` |
| Comments | `# ...` |

It does not have variables (other than `$?`), wildcards, `;`, `&&`, `||`,
subshells, scripting constructs, history or line editing. The unsupported
operators give a syntax error; `*` and `$NAME` are passed to the command as they
are. Do not use it as your login shell.

## How it works

| File | Job |
| --- | --- |
| [`src/parser.c`](src/parser.c) | Turns a line into a pipeline: words, quotes, redirections, `&` |
| [`src/jobs.c`](src/jobs.c) | Starts pipelines, waits for them, keeps the job list, owns the terminal |
| [`src/builtins.c`](src/builtins.c) | Commands that must run inside the shell, such as `cd` |
| [`src/main.c`](src/main.c) | Reads lines and connects the other three |

Some decisions worth knowing when you read the code:

- **Each pipeline is one process group.** Ctrl-C and Ctrl-Z reach every process
  in it, and never the shell.
- **There is no `SIGCHLD` handler.** Children are collected just before each
  prompt and while waiting for a foreground job. That leaves no race between a
  handler and the code that edits the job list.
- **`setpgid` is called in both parent and child**, so it does not matter which
  of them runs first after `fork`.
- **The child takes the terminal before it restores the default signals.** In the
  other order, `tcsetpgrp` from a background group would stop it with `SIGTTOU`.
- **Terminal settings are saved per job**, so stopping or killing a full-screen
  program does not leave the prompt in a broken state.

## Tests

```sh
make test        # normal build
make test-asan   # the same tests with AddressSanitizer and UBSan
```

The job control tests run the shell on a pseudo-terminal and send it real Ctrl-C
and Ctrl-Z key presses.

## Where it came from

TinyShell began as a three-part university lab assignment. The original submissions
are kept as they were, with their reports in Greek:

1. [`tinyshell/`](tinyshell): prompt, `PATH` lookup, `fork` and `execve`
2. [`tinyshell_phase2/`](tinyshell_phase2): redirection and pipes
3. [`tinyshell_phase3/`](tinyshell_phase3): job control

Each phase was a separate program, and phase 3 did not include the pipes of phase
2. The code in `src/` brings them together in one shell. It was rewritten with the
help of Claude Code.

## Contributing

Bug reports and pull requests are welcome. Please add a test for what you change
and run `make test test-asan` first. The aim is to stay small and readable, so for
a larger feature open an issue before you write it.

## License

[MIT](LICENSE). The lab assignment texts (`ekfonisi.txt` in each phase folder) are
not part of it: they belong to whoever wrote the assignment.
