---
name: idiff-bridge
description: Guida italiana alla creazione di adattatori per caricare confronti, registrare azioni in idiff e restituire giudizi a un servizio.
---

# idiff-bridge

[English](SKILL.md) · [idiff](../../README-it.md) · [GitHub](https://github.com/erathaowl/idiff)

Dalla cartella dello strumento usa [la guida di configurazione](README-it.md) e il [modello](template/README-it.md). Il launcher carica il framework `idiff_bridge`. Ogni comando produce JSON su stdout. Gli adattatori si trovano sotto `~/.config/idiff-bridge/adapters` o `IDIFF_BRIDGE_ADAPTERS`. La cartella di configurazione segue `XDG_CONFIG_HOME`.

## Comandi

```bash
./idiff-bridge adapters
./idiff-bridge new review
./idiff-bridge doctor review
./idiff-bridge run review open --param batch=b1
./idiff-bridge url 'idiff-bridge://review/open?batch=b1'
./idiff-bridge current
./idiff-bridge advance --step 1
```

Su macOS `./idiff-bridge install-url-handler` installa il gestore dei link. Usa `--app-dir DIR` per scegliere la destinazione.

## Scrivere un adattatore

1. Crea il progetto con `new` e rispondi alle cinque domande del modello. Configura server e token tramite il file TOML o `IDIFF_BRIDGE_<NAME>_<KEY>`.
2. In `adapter.py` converti la risposta in `Group(name, items, description, meta)` e `Item(url, title, description)`. Mantieni il legame con il servizio in `meta`.
3. Usa `ctx.http.get_json` e `ctx.http.post_json`. In caso di errore solleva `BridgeError` con il messaggio del servizio.
4. Definisci `[[buttons]]` e `[params.<action>.<arg>]` nel manifesto. I tipi dichiarati hanno precedenza sulle annotazioni. Registra i pulsanti con `ctx.show_config`.
5. Prova con `FakeIdiff(auto_load=True)` e `FakeService` in `idiff_bridge.testing`. Verifica `doctor` e il collegamento di lettura in una finestra reale.

## API e regole

`ctx.show_config(groups, group=None, index=0)` apre il confronto. Usa `ctx.current_group()` per i metadati, `ctx.advance(step)` per navigare e `ctx.notify(text)` per gli avvisi. Sono disponibili `ctx.settings`, `ctx.config_file(template)`, `ctx.idiff.call(method, params)` e `ctx.register_buttons()`. `ctx.act(labels, params, replace=False)` aggiunge pulsanti a quelli della sessione.

Qualsiasi pagina può aprire un link. Limita `@action(url=True)` alle letture e riserva gli invii ad azioni esplicite. Lascia stdout al protocollo JSON. Usa percorsi relativi sotto il JSON o URL HTTP(S). Tieni le funzioni specifiche del servizio nell’adattatore.
