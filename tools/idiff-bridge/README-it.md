# idiff-bridge

[English](README.md) · [idiff](../../README-it.md) · [GitHub](https://github.com/erathaowl/idiff)

Collega una finestra di idiff a un servizio esterno. Un adattatore carica i gruppi, propone pulsanti e invia le decisioni al servizio. Il framework usa la libreria standard. L’avvio di azioni dalla GUI richiede macOS o Linux.

## Provare il modello

Lavora in [tools/idiff-bridge](https://github.com/erathaowl/idiff/tree/master/tools/idiff-bridge) con Python 3.11+ su Linux o macOS. Mantieni [idiffctl](../idiffctl/README-it.md) nella cartella accanto per il trasporto. L’esempio crea l’adattatore `review`. Sostituisci il server di esempio con il tuo servizio.

```bash
./idiff-bridge new review
./idiff-bridge adapters
export IDIFF_BRIDGE_REVIEW_SERVER=https://review.example.org
./idiff-bridge doctor review
./idiff-bridge run review open --param batch=b1
./idiff-bridge current
./idiff-bridge advance --step 1
```

Ripeti `--param KEY=VALUE` per altri argomenti. `./idiff-bridge url 'idiff-bridge://review/open?batch=b1'` richiama la stessa azione di lettura. Su macOS `install-url-handler` accetta `--app-dir DIR`. [Modello](template/README-it.md) · [Guida agli adattatori](SKILL-it.md) · [RPC](../../docs/rpc-design-it.md).

## File e configurazione

La cartella di base è `$XDG_CONFIG_HOME/idiff-bridge` oppure `~/.config/idiff-bridge`. In `adapters/review` trovi il manifesto `adapter.toml`, il codice `adapter.py` e le prove `test_adapter.py`. `IDIFF_BRIDGE_ADAPTERS` cambia la cartella degli adattatori. Apri la cartella indicata da `new` per personalizzarla.

Le impostazioni sono in `review.toml` nella cartella di base. Mantieni i permessi a 600 perché il file è in chiaro. Le variabili `IDIFF_BRIDGE_REVIEW_SERVER` e `IDIFF_BRIDGE_REVIEW_TOKEN` hanno precedenza. Le impostazioni riservate non vengono copiate negli argomenti dei pulsanti. Verifica che il processo avviato da idiff possa leggere quelle necessarie.

## Gruppi, pulsanti e immagini

`ctx.show_config` scrive il JSON, lo apre con `comparison_config.load` e seleziona il gruppo. Sotto `$XDG_CACHE_HOME/idiff-bridge` la sessione associa i nomi dei gruppi a `Group.meta`. `ctx.current_group()` usa `state.get` e la chiave `config:<nome>` per ritrovare i metadati. I nomi devono essere univoci.

Il manifesto definisce i pulsanti in `[[buttons]]`. `actions.set` li registra e il clic avvia il comando con `IDIFF_PID`. Il bridge mantiene `XDG_CONFIG_HOME`, `XDG_CACHE_HOME`, `IDIFF_BRIDGE_ADAPTERS` e `IDIFF_BIN` se impostati. Per le immagini usa percorsi relativi alla cartella del JSON o URL HTTP(S). idiff cerca anche fino a tre cartelle superiori. I percorsi senza schema mancanti falliscono localmente. Salvare i tag nel JSON è distinto dall’invio di un giudizio al servizio.

## Collegamenti macOS e test

`./idiff-bridge install-url-handler` crea normalmente `~/Applications/idiff-bridge-link.app` e registra lo schema `idiff-bridge`. Ripeti dopo aver spostato il programma perché il percorso è incorporato. Esegui `python3 -m unittest discover -s tests` dalla cartella dello strumento. I test del singolo adattatore risiedono nella sua cartella.
