# idiffctl

[Italiano](README-it.md) · [idiff](../../README.md) · [GitHub](https://github.com/erathaowl/idiff)

Command-line client for the JSON-RPC server that every running idiff
window hosts (`/tmp/idiff-<pid>.sock` on POSIX, `\\.\pipe\idiff-<pid>`
on Windows). It is meant for scripts and AI agents: every command prints
one JSON document on stdout, errors go to stderr, and the exit status
says what went wrong.

It needs Python 3.8 or newer and nothing outside the standard library,
so there is no virtual environment to set up.

```bash
python3 tools/idiffctl/idiffctl.py open a.png b.png
python3 tools/idiffctl/idiffctl.py view --group-mode none
python3 tools/idiffctl/idiffctl.py select a.png b.png
python3 tools/idiffctl/idiffctl.py ref a.png
python3 tools/idiffctl/idiffctl.py state --brief
python3 tools/idiffctl/idiffctl.py metrics
python3 tools/idiffctl/idiffctl.py sample 120 80
python3 tools/idiffctl/idiffctl.py view --mode difference
python3 tools/idiffctl/idiffctl.py shot out.png
```

## Command reference

From the repository root run `python3 tools/idiffctl/idiffctl.py COMMAND`. Use `python` in PowerShell. Add `--help` to a command for its accepted values. Global options are `--pretty`, `--timeout SECONDS` (30 by default) and `--pid PID`.

| Command | Arguments and effect |
|---|---|
| `instances` | Discover live windows. |
| `open PATH...` | Load or launch. `--new` starts a separate window. `--bin PATH` selects the binary. `--wait SECONDS` controls startup (20 by default). |
| `state` | `--brief` omits the full list of entries. |
| `load PATH...`, `rm ENTRY` | Append files or remove an entry from the running library. |
| `ref ENTRY` | Set the reference. |
| `select ENTRY...` | Replace the selection. Alternatives are `--group ENTRY`, `--range FROM TO` and `--clear`. |
| `view` | `--mode split/overlay/difference/reveal`, `--slider 0..1`, `--orientation vertical/horizontal/free`, `--angle DEGREES` (clockwise from vertical), `--swapped` or `--no-swapped`, `--group-mode none/by_name/by_folder`, `--channel none/rgb/r/g/b/a/y/u/v`. Pick one value per option. |
| `view` | `--zoom 1` = 1:1, `--pan-x` and `--pan-y` in screen pixels. |
| `view --mode reveal` | `--radius`, `--gain`, `--smooth` / `--no-smooth`, `--normalize` / `--no-normalize`, `--normalize-sigma`, `--palette gray/inferno/viridis/coolwarm`, `--reveal-channel luma/red/green/blue/chroma_rg/chroma_by/lab_a/lab_b`. |
| `frame N` | Jump to a zero-based frame. |
| `metrics [--ref ENTRY] [ENTRY...]` | Compare targets to the reference. Identical images yield `identical=true` and `psnr=null`. |
| `sample X Y [ENTRY...]` | Read native pixel values. Check each result for an error. |
| `shot PATH` | Export PNG or JPEG. `--mode` and the Overlay options above apply only to this snapshot. |
| `call METHOD [PARAMS]` | Send a [JSON-RPC request](../../docs/rpc-design.md). Quote the JSON and use absolute paths. |

After a load, a sort or a removal, refresh indices with `state`. Use an index for duplicates. Verify the expected paths after `comparison_config.load`. Use the GUI to save configuration tags.

## Conventions

- **ENTRY** arguments name a library entry. A decimal number is an
  index; anything else is a path. idiff matches it verbatim against the
  `path` values `state` reports or, failing that, as the same file
  (symlinks and `.` / `..` resolved).
- Relative paths are made absolute before they are sent, because idiff
  resolves paths against its own working directory, not the caller's.
- **Target instance**: `--pid`, else `$IDIFF_PID`, else the only running
  instance. Global options (`--pid`, `--timeout`, `--pretty`) may appear
  before or after the command name.
- **`open`** loads into the target instance, or starts idiff when none is
  running (`--new` always starts one). The executable is `--bin`, else
  `$IDIFF_BIN`, else `idiff` on `PATH`, else `idiff.app` in
  `/Applications` or `~/Applications` (macOS), else this repository's
  `build/src/app/`.

## Exit status

| Code | Meaning |
|---|---|
| 0 | success |
| 1 | idiff rejected the request (JSON-RPC error; message on stderr) |
| 2 | usage error |
| 3 | no idiff instance is running |
| 4 | several instances are running and none was chosen, or the chosen pid is not running |
| 5 | connection failure or timeout (the request may still have taken effect) |

## Agent skill

[`SKILL.md`](SKILL.md) makes this directory a skill for coding agents
that load `SKILL.md` skills, such as CodeBuddy and pi. It tells the agent
when to use idiffctl and how. Install it by symlinking the directory
into the agent's skill directory, from the repository root:

```bash
ln -s "$PWD/tools/idiffctl" ~/.codebuddy/skills/idiffctl
ln -s "$PWD/tools/idiffctl" ~/.pi/agent/skills/idiffctl
```

## Files

- `SKILL.md`: the agent skill.
- `idiff_client.py`: transport, framing and instance discovery. The MCP
  server in `tools/idiff-mcp/` imports it as well.
- `idiffctl.py`: the command-line interface.
- `test_idiffctl.py`: tests against fake servers (POSIX). ctest runs
  them as `idiffctl`; by hand, run `python3 -m unittest test_idiffctl`
  in this directory.
