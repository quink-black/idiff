# Modello di adattatore

[English](README.md) · [idiff](https://github.com/erathaowl/idiff/blob/master/README-it.md) · [GitHub](https://github.com/erathaowl/idiff)

Usa `./idiff-bridge new review` per copiare il modello. Personalizza [adapter.toml](https://github.com/erathaowl/idiff/blob/master/tools/idiff-bridge/template/adapter.toml), il modulo Python e [i test](https://github.com/erathaowl/idiff/blob/master/tools/idiff-bridge/template/test_adapter.py).

## Cinque domande per progettare l’integrazione

1. Chi avvia l’azione? Un link, un pulsante nella GUI o un comando da shell? Consenti `@action(url=True)` soltanto per la lettura.
2. Quale risposta fornisce il servizio? Centralizza in una funzione la conversione a `Group` e `Item`.
3. Quale identificatore collega il gruppo al servizio? Salvalo in `Group.meta` e recuperalo da `ctx.current_group()["meta"]`.
4. Quali decisioni inviare? Definisci un’azione per ognuna, con `[[buttons]]` e tipi in `[params.<action>.<arg>]`.
5. Manca una funzione? Consulta il [riferimento RPC](https://github.com/erathaowl/idiff/blob/master/docs/rpc-design-it.md). Lascia nell’adattatore la logica specifica del servizio.

## Contratto del modello

`open` legge `GET /api/config?batch=b1`. Ogni gruppo richiede nome ed elenco di voci con `path`. Il titolo `title` è facoltativo. `meta.case_id` resta nella sessione del bridge. Adatta `_groups_from` in [adapter.py](https://github.com/erathaowl/idiff/blob/master/tools/idiff-bridge/template/adapter.py) alla risposta del servizio.

```json
{"groups":[{"name":"case-7","meta":{"case_id":7},"items":[{"path":"input/a.png","title":"A"}]}]}
```

Nel modello il pulsante **Mark reviewed** (Alt+1) invoca `mark`. In questo esempio invia `{"case":7,"verdict":"reviewed"}` a `/api/verdict` e passa al gruppo successivo. Prova prima con i servizi simulati.

## Prima della distribuzione

- [ ] `./idiff-bridge doctor review` conferma le verifiche.
- [ ] `PYTHONPATH="$PWD" python3 -m unittest discover -s "$HOME/.config/idiff-bridge/adapters/review"` passa dalla cartella del bridge con la configurazione predefinita.
- [ ] Solo le letture sono accessibili da URL. Server e token provengono da `ctx.settings`.
- [ ] Gli errori del servizio emergono come `BridgeError` con codice e messaggio.
- [ ] La documentazione del servizio indica come installare il gestore dei link quando necessario.
