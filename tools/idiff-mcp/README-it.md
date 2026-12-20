# idiff-mcp

[English](README.md) · [idiff](../../README-it.md) · [GitHub](https://github.com/erathaowl/idiff)

Il server traduce le chiamate MCP su stdio in richieste JSON-RPC per la finestra idiff. Su POSIX usa `/tmp/idiff-<pid>.sock` e su Windows `\\.\pipe\idiff-<pid>`. Se il client può eseguire comandi, [idiffctl](../idiffctl/README-it.md) usa lo stesso trasporto e richiede solo Python.

## Installazione dal fork

Usa un [clone completo](https://github.com/erathaowl/idiff/tree/master/tools). I pacchetti 0.8.1 includono `idiff-mcp` senza il modulo condiviso [idiff_client.py](../idiffctl/idiff_client.py). Se compare `ModuleNotFoundError: idiff_client`, esegui la configurazione dal clone e indica al client lo script del clone. Mantieni le due cartelle affiancate.

### macOS / Linux

```bash
cd tools/idiff-mcp
bash setup.sh
```

### Windows

```powershell
Set-Location tools/idiff-mcp
.\setup.ps1
```

Gli script creano `.venv`, installano [mcp 1.x](requirements.txt) e stampano una configurazione JSON. Copia i percorsi assoluti dell’interprete e dello script nella configurazione stdio del client. Avvia idiff, riavvia il client e prova `list_instances` e `get_state`.

## Scelta della finestra

Con una sola istanza il collegamento è automatico. Se nessuna è attiva avvia idiff. Con più finestre usa `list_instances` e confronta il PID con `idiff:<pid>` nella barra di stato. Imposta `IDIFF_PID` nell’ambiente del server MCP e riavvia il client. Il server legge la variabile a ogni chiamata e rifiuta il ripiego su altre finestre. Gli errori impostano `isError`.

## Strumenti

Per confrontare due file usa `load_images`, controlla `get_state`, imposta `set_selection` e `set_reference`. Con `set_view_mode` scegli la vista, poi leggi `metrics_compare` o salva con `screenshot`. Per due fotogrammi usa `duplicate_image` e gli indici distinti. Percorsi condivisi richiedono un indice. Il server apre una connessione per chiamata. Il rilevamento usa internamente `app.identity`.

| Strumento | Metodo con [parametri e risultati](../../docs/rpc-design-it.md) |
|---|---|
| `list_instances` | `app.list_instances` |
| `get_state` | `state.get` |
| `load_images` | `library.load` |
| `duplicate_image` | `library.duplicate` |
| `set_reference` | `library.set_reference` |
| `list_comparisons` | `library.list_comparisons` |
| `set_comparison_reference` | `library.set_comparison_reference` |
| `remove_image` | `library.remove` |
| `set_selection` | `selection.set` |
| `set_view_mode` | `view.set_mode` (opzioni Overlay: `slider`, `orientation`, `angle`, `swapped`) |
| `set_reveal` | `view.set_reveal` |
| `set_group_mode` | `view.set_group_mode` |
| `set_group_by_name` | `view.set_group_by_name` |
| `screenshot` | `view.screenshot` (modalità e opzioni Overlay valide solo per questa esportazione) |
| `set_zoom_pan` | `view.set_zoom_pan` |
| `set_channel_view` | `view.set_channel` |
| `select_group` | `selection.select_group` |
| `select_range` | `selection.select_range` |
| `load_comparison_config` | `comparison_config.load` |
| `switch_comparison_group` | `comparison_config.switch_group` |
| `get_actions` | `actions.get` |
| `set_actions` | `actions.set` |
| `run_action` | `actions.run` |
| `set_timeline_frame` | `timeline.set_frame` |
| `set_frame_offset` | `timeline.set_frame_offset` |
| `reload_all` | `library.reload_all` |
| `set_loader_backend` | `library.set_loader_backend` |
| `metrics_compare` | `metrics.compare` |
| `pixel_sample` | `pixel.sample` |

Per modificare i tag e salvare il JSON usa il menu File di idiff. Il codice del server è in [idiff_mcp_server.py](idiff_mcp_server.py).
