# idiff-bridge

[Italiano](README-it.md) · [idiff](../../README.md) · [GitHub](https://github.com/erathaowl/idiff)

Adapts idiff to one external service per adapter. The framework loads a
comparison config into idiff, tells an adapter which group the window
shows, and starts the commands behind the buttons in idiff's actions
panel. idiff stays a general-purpose comparison tool; every
service-specific decision lives in an adapter.

## Run the template

Run in [tools/idiff-bridge](https://github.com/erathaowl/idiff/tree/master/tools/idiff-bridge) with Python 3.11+ on Linux or macOS. Leave [idiffctl](../idiffctl/README.md) beside it for transport. The example uses an adapter named `review`. Replace the sample server with your service.

```bash
./idiff-bridge new review
./idiff-bridge adapters
export IDIFF_BRIDGE_REVIEW_SERVER=https://review.example.org
./idiff-bridge doctor review
./idiff-bridge run review open --param batch=b1
./idiff-bridge current
./idiff-bridge advance --step 1
```

Repeat `--param KEY=VALUE` for extra arguments. `./idiff-bridge url 'idiff-bridge://review/open?batch=b1'` invokes the same read-only action. On macOS `install-url-handler` accepts `--app-dir DIR`. [Template](template/README.md) · [Adapter guide](SKILL.md) · [RPC](../../docs/rpc-design.md).

Requires Python 3.11 or newer (adapter.toml is read with `tomllib`).
The framework only uses the standard library. It runs on macOS and Linux:
the panel buttons start commands through `env`, and idiff's own
`ProcessLauncher` is not implemented on Windows, so actions do not work
there.

Settings, including a bearer token, are plain text in
`<config>/idiff-bridge/<name>.toml`; keep that file at mode 600
(`doctor` warns otherwise). Prefer `IDIFF_BRIDGE_<NAME>_TOKEN` in the
environment where a file is not acceptable.

## What an adapter is

Three files in `<config>/idiff-bridge/adapters/<name>`:

| File | Contents |
|---|---|
| `adapter.toml` | name, entry class, settings, panel buttons, argument types |
| `adapter.py` | the Adapter class: one `@action` method per operation |
| `test_adapter.py` | tests against `idiff_bridge.testing`'s fakes |

`template/` is a complete working adapter; `idiff-bridge new <name>` copies
it. `SKILL.md` teaches a coding agent to write one.

## How an action reaches idiff

`ctx.show_config(groups, group)` writes a comparison-config JSON, calls
`comparison_config.load`, switches to the named group, and records the
group name to `Group.meta` mapping in a session file under
`$XDG_CACHE_HOME/idiff-bridge`. `ctx.current_group()` later reads
`state.get`, takes the active `config:<name>` key, and returns the meta
from that record. A verdict therefore names the object on the service
without idiff knowing anything about the service.

idiff's session buttons come from the `actions.set` RPC method; the
`[[buttons]]` in the manifest are sent there by `show_config`. A click
runs `env <vars> idiff-bridge run <adapter> <action>` with `IDIFF_PID` set,
which is how the action finds the window that invoked it. The button runs
in idiff's environment, so `XDG_CONFIG_HOME`, `XDG_CACHE_HOME`,
`IDIFF_BRIDGE_ADAPTERS` and `IDIFF_BIN` are copied from the registering
process into the command; settings variables are not, because they hold
secrets.

## Images

idiff resolves a config entry's path against the directory holding the
config file and up to three parent directories, and downloads only when
none of them has the file. Use relative paths below the JSON directory or HTTP(S) URLs with a local mirror. Missing bare paths fail locally. Use [the format guide](../../docs/comparison-config-format.md) to plan the layout. Saving tags edits the local comparison document. Sending a verdict requires a separate adapter action.

## macOS link handler

`idiff-bridge install-url-handler` compiles `~/Applications/idiff-bridge-link.app`,
registers the `idiff-bridge` scheme, and passes each link to `idiff-bridge
url`. Reinstall after moving this directory: the CLI path is baked in.

## Tests

    python3 -m unittest discover -s tests          # framework
    cd tests && python3 -m unittest               # same

Adapter tests live with the adapter; `idiff-bridge new` produces one that
already passes.

## Layout

    idiff-bridge          launcher (adds this directory to sys.path)
    idiff_bridge/         framework
    template/             copy-me adapter
    tests/                framework tests
    SKILL.md              instructions for a coding agent
