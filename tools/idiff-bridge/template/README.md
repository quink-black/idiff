# Adapter template

[Italiano](README-it.md) · [idiff](https://github.com/erathaowl/idiff/blob/master/README.md) · [GitHub](https://github.com/erathaowl/idiff)

Copy this directory to `<config>/idiff-bridge/adapters/<name>` (or run
`idiff-bridge new <name>`), then edit `adapter.toml` and `adapter.py`.
Three files are the whole adapter: the manifest, the code, and its test.

## The five questions

Answering them fixes the shape of the adapter; the template's comments say
where each answer goes.

1. **Who triggers it?** A link from the service's own page, a button in
   idiff's actions panel, or a shell command. Only an action that merely
   *shows* something may carry `@action(url=True)`; any web page can send
   a link.
2. **What does the service return?** Write the endpoint down, then map it
   to `Group`/`Item` in one helper. Keep the mapping in one function.
3. **How does a group map back to the service's object?** Put its id in
   `Group.meta`. idiff never sees meta; `ctx.current_group()["meta"]`
   hands it back, which is what a verdict needs.
4. **Which user actions must reach the service?** Each one is an action,
   each action gets a `[[buttons]]` entry, and its arguments get a
   `[params.<action>.<arg>]` type.
5. **Is something missing from idiff?** Check the RPC methods first
   (`docs/rpc-design.md`). A change belongs in idiff itself only when a
   user with no service would want it too; anything else lives here.

## Checklist before offering the adapter

- [ ] `idiff-bridge doctor <name>` reports every check as ok.
- [ ] `python3 -m unittest discover -s <adapter dir>` passes with the
      checkout on `PYTHONPATH`.
- [ ] Only read-only actions carry `url=True`.
- [ ] The service address and token come from `ctx.settings`, never from
      the code or from a link.
- [ ] Every service error surfaces as `BridgeError` with the status code
      and the server's message.
- [ ] The README of the service repository says how to install the link
      handler (`idiff-bridge install-url-handler`) where needed.


## Template contract

`open` reads `GET /api/config?batch=b1`. Each group needs a name and a list of items with `path`. Optional `title` labels each image. `meta.case_id` stays in the bridge session. Adapt `_groups_from` in [adapter.py](https://github.com/erathaowl/idiff/blob/master/tools/idiff-bridge/template/adapter.py) to match the service.

```json
{"groups":[{"name":"case-7","meta":{"case_id":7},"items":[{"path":"input/a.png","title":"A"}]}]}
```

The template’s **Mark reviewed** button (Alt+1) calls `mark`. It posts `{"case":7,"verdict":"reviewed"}` to `/api/verdict` for this example and advances one group. Test against fakes first.
