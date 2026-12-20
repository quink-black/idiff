# idiff JSON-RPC 2.0 e MCP · 0.8.1

[English](rpc-design.md) · [idiff](../README-it.md) · [GitHub](https://github.com/erathaowl/idiff)

## 1. Stato condiviso

La GUI e i client esterni operano sullo stesso `AppController`. Ogni finestra ha un proprio PID. Una modifica inviata alla finestra sbagliata cambia la sessione dell’utente. Verifica `app.identity` o `instances` prima di cambiare selezione o caricare dati.

## 2. Trasporto e ciclo di vita

Su POSIX ogni istanza ascolta su `/tmp/idiff-<pid>.sock`. Windows usa la named pipe `\\.\pipe\idiff-<pid>`. Il protocollo locale incapsula JSON UTF-8 in frame con prefisso di quattro byte big-endian che indica la lunghezza in byte del JSON. Limite di 64 MiB per frame. Il seguente esempio rappresenta il contenuto dopo il prefisso.

```json
{"jsonrpc":"2.0","id":1,"method":"state.get","params":{}}
```

Asio gestisce il trasporto su un thread di I/O. Su Windows un thread gestisce anche l’accettazione. `RpcServer::drain()` esegue le richieste sul thread principale. Le operazioni onerose possono quindi bloccare la GUI. Dopo un timeout verifica lo stato prima di ripetere una modifica. Il protocollo usa richieste e risposte, senza sottoscrizioni agli eventi.

Su POSIX la pulizia dei socket obsoleti verifica sia la risposta sia l’esistenza del processo. Una coda piena può sembrare un socket inattivo. Il proprietario ricrea il listener se il percorso sparisce o si verifica un errore di accettazione, con attese progressive da 50 ms a 1 s. Windows elimina le pipe alla chiusura del processo.

## 3. Componenti

| Componente | Responsabilità |
|---|---|
| [Dispatcher](../src/app/rpc/rpc_dispatcher.cpp) | Protocollo JSON-RPC, richieste singole e batch, notifiche ed errori |
| [Server](../src/app/rpc/rpc_server.cpp) | Frame, trasporto e coda |
| [POSIX](../src/app/rpc/socket_paths.cpp) e [Windows](../src/app/rpc/socket_paths_win32.cpp) | Nomi e individuazione delle istanze |
| [Metodi](../src/app/app_rpc_methods.cpp), [parametri](../src/app/rpc_params.cpp) e [interrogazioni](../src/app/rpc_queries.cpp) | Gestori, risoluzione delle voci, pixel e metriche |
| [Compositore](../src/app/screenshot_composer.cpp) | Esportazione condivisa con la GUI |
| [Client Python](../tools/idiffctl/idiff_client.py) | Trasporto comune a CLI e MCP |
| [Test](../tests/) | Dispatcher, trasporto, socket, parametri, selezione, gruppi e interrogazioni |

## 4. Riferimento dei 30 metodi

`entry` indica **uno solo** fra `index` intero e `path` stringa. Per esempio, per `library.set_reference` invia `{"index":0}`. idiff cerca prima il percorso esatto e poi lo stesso file risolvendo collegamenti e componenti relativi. Se più voci coincidono usa l’indice restituito dallo stato. Gli indici partono da zero e possono cambiare. Il suffisso ? indica un parametro facoltativo.

| Metodo | Parametri | Risultato |
|---|---|---|
| `app.identity` | nessuno | `{name, pid, socket, label}` |
| `app.list_instances` | nessuno | `{self_pid, self_socket, self_label, instances:[{path,pid,alive,removed,self?,label?}]}` |
| `state.get` | nessuno | `{identity, entries:[{index,path,filename,label,width,height,frames,frame_offset,cached_frame}], selection:[int], reference:int\|null, explicit_reference:bool, group_mode:"none"\|"by_name"\|"by_folder", group_by_name:bool, view:{mode,slider,orientation,angle,swapped,zoom,pan_x,pan_y,channel_view,reveal:{radius,gain,smooth,channel,normalize,normalize_sigma,palette}}, timeline:{current_frame,total_frames,fps}, comparison_references:{key->path}, current_comparison_key:string\|null}` |
| `library.load` | `{paths:[string]}` | `{added:int, total:int}` |
| `library.duplicate` | `{entry, frame_offset?:int}` | `{index:int, total:int}` |
| `library.set_reference` | `{entry}` | `{}` |
| `library.list_comparisons` | nessuno | `[{key,name,current,entries:[{index,path,filename,directory,is_reference}],reference_path?}]` |
| `library.set_comparison_reference` | `{key:string, path:string}` | `{}` |
| `library.remove` | `{entry}` | `{}` |
| `library.reload_all` | nessuno | `{}` |
| `library.set_loader_backend` | `{backend:"imagemagick"\|"opencv"\|"ffmpeg"}` | `{backend}` |
| `selection.set` | `{indices:[int]}` oppure `{entries:[int\|string]}` | `{}` |
| `selection.select_group` | `{entry}` | `{changed:bool, indices:[int]}` |
| `selection.select_range` | `{from:int, to:int}` | `{changed:bool, indices:[int]}` |
| `view.set_mode` | `{mode:"split"\|"overlay"\|"difference"\|"reveal", slider?:float, orientation?:string, angle?:float, swapped?:bool}` | `{}` |
| `view.set_group_mode` | `{mode:"none"\|"by_name"\|"by_folder"}` | `{}` |
| `view.set_group_by_name` | `{enabled:bool}` | `{}` |
| `view.set_reveal` | `{radius?:number(1..1000 px), gain?:number(0.1..1000), smooth?:bool, channel?:"luma"\|"red"\|"green"\|"blue"\|"chroma_rg"\|"chroma_by"\|"lab_a"\|"lab_b", normalize?:bool, normalize_sigma?:number(1..1000 px), palette?:"gray"\|"inferno"\|"viridis"\|"coolwarm"}` | `{}` |
| `view.set_zoom_pan` | `{zoom?:float, pan_x?:float, pan_y?:float}` | `{}` |
| `view.set_channel` | `{channel:"r"\|"g"\|"b"\|"a"\|"y"\|"u"\|"v"\|"none"\|"rgb"}` | `{}` |
| `view.screenshot` | `{path:string, mode?, slider?, orientation?, angle?, swapped?}` | `{path,width,height,bytes}` |
| `comparison_config.load` | `{path:string}` | `{entries:int, groups:int, current_group:int}` |
| `comparison_config.switch_group` | `{group_index:int}` | `{entries:int, current_group:int}` |
| `actions.set` | `{actions:[{label:string, command:[string], key?:string}]}` | `{count:int}` |
| `actions.run` | `{index:int}` | `{}` |
| `timeline.set_frame` | `{frame:int}` | `{current_frame:int}` |
| `timeline.set_frame_offset` | `{entry, offset:int}` | `{index:int, offset:int}` |
| `actions.get` | nessuno | `{actions:[{label,command,key,origin:"user"\|"session"}]}` |
| `metrics.compare` | `{ref?:entry, targets?:[entry]}` | `{ref:{index,path}, results:[{index,path,psnr,ssim,mse,identical} \| {index,path,error}]}` |
| `pixel.sample` | `{x:int, y:int, entries?:[entry]}` | `{x,y,samples:[{index,path,kind,channels,depth,values,text} \| {index,path,error}]}` |

### Utilizzo ed errori

- `library.duplicate` richiede una sorgente con almeno due fotogrammi. La copia condivide il percorso. L’offset si ferma agli estremi. `library.remove` scarica una voce dalla libreria. `library.set_loader_backend` ricarica le immagini, mentre il decoder GIF segue una scelta separata.
- `selection.set` accetta un solo elenco di indici o di voci. Verifica tutta la richiesta prima della modifica. Per una selezione libera usa `view.set_group_mode` con `none`. `view.set_group_by_name` è un alias storico.
- In Overlay `slider` è limitato a 0..1 lungo la normale al divisore (0.5 lo centra). `orientation` accetta `vertical` (predefinito), `horizontal` o `free` (mantiene l’angolo). `angle` indica i gradi in senso orario dalla verticale e da solo attiva Free. Gli orientamenti fissi richiedono angoli coerenti (0 o 90). `swapped` inverte solo i lati visibili. I campi omessi mantengono i valori della sessione. `view.screenshot` applica le opzioni solo all’esportazione, con una linea sottile senza maniglie. Usa il ritaglio visibile se il layout corrisponde alla modalità richiesta, altrimenti l’intera immagine.
- In Reveal il raggio determina la scala dello sfondo, gain amplifica il residuo, smooth riduce la grana e normalize usa la grandezza locale alla scala normalize_sigma. I limiti RPC possono essere più ampi dei cursori grafici. Zoom 1 indica la scala reale e il pan è in pixel dello schermo.
- `metrics.compare` confronta normalmente Ref con le altre selezioni. Su immagini identiche `identical` vale true e PSNR è null. `pixel.sample` usa coordinate native, partendo dal riferimento. Un errore di decodifica, dimensioni incompatibili o coordinate fuori immagine produce un errore per la singola voce. I risultati validi restano disponibili.
- `actions.set` sostituisce i pulsanti di sessione. Con un array vuoto restano quelli dell’utente, elencati per primi. `actions.run` restituisce il controllo all’avvio del processo. Gli argomenti sono separati e il processo riceve `IDIFF_PID`.
- `-32602` segnala parametri errati, `-32603` un errore interno, per esempio durante la scrittura. Verifica il messaggio restituito e il metodo invocato.

## 5. Strumenti MCP

`app.identity` serve al rilevamento interno. Per le altre operazioni usa la tabella seguente. Con più processi scegli il PID tramite `list_instances` e configura `IDIFF_PID`. Un errore del tool imposta `isError`.

| Tool | Metodo RPC |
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
| `set_view_mode` | `view.set_mode` |
| `set_reveal` | `view.set_reveal` |
| `set_group_mode` | `view.set_group_mode` |
| `set_group_by_name` | `view.set_group_by_name` |
| `screenshot` | `view.screenshot` |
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

## 6. Integrazione dei client

[CLI](../tools/idiffctl/README-it.md) · [MCP](../tools/idiff-mcp/README-it.md) · [Bridge](../tools/idiff-bridge/README-it.md) · [JSON](comparison-config-format-it.md)

Apri prima una finestra. Dalla radice del repository verifica il PID e poi richiedi lo stato. Sostituisci 12345 con il PID effettivo.

```bash
python3 tools/idiffctl/idiffctl.py instances
python3 tools/idiffctl/idiffctl.py --pid 12345 state --brief
python3 tools/idiffctl/idiffctl.py --pid 12345 call view.set_mode '{"mode":"overlay","slider":0.4}'
```

Su Windows usa `python` da PowerShell. Nelle chiamate dirette usa percorsi assoluti. Rileggi lo stato dopo le modifiche. I gruppi possono impedire selezioni trasversali e Pairwise può limitarle a due elementi. `state.get` riporta i nomi visualizzati dei canali. Invia valori minuscoli a `view.set_channel`. Un caricamento JSON fallito può restituire la sessione precedente. Verifica i percorsi attesi.

Nella 0.8.1 usa la GUI per modificare e filtrare i tag, attivare Pairwise e salvare il JSON. `view.screenshot` esporta un’immagine. Per aggiungere metodi aggiorna [gestori](../src/app/app_rpc_methods.cpp), validazione, test, schemi dei client ed entrambe le tabelle. Esegui CTest e verifica separatamente le pipe Windows e i socket POSIX.
