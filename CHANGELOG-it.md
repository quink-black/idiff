# Cronologia delle modifiche

[English](CHANGELOG.md) · [idiff](README-it.md) · [GitHub](https://github.com/erathaowl/idiff)

Le modifiche sono raggruppate per versione.

## Modifiche non pubblicate

- Media List: modifica i tag dal menu contestuale, disponi i badge colorati sotto il nome o sulla stessa riga e usa **Filters** o **Clear** con conferma per tutti i gruppi. La disposizione viene salvata separatamente dal JSON di confronto.
- Con il focus sull’elenco in modalità Pairwise, ↑/↓ cambiano candidata senza spostare il riferimento.
- Mostra i file locali nel gestore di sistema o copia gli originali con **Save As...**. Su Linux, se la selezione non è disponibile, si apre la cartella.

- Guide aggiornate e nuove edizioni italiane con collegamenti reciproci.

## [0.8.1](https://github.com/erathaowl/idiff/tree/v0.8.1) - 2026-12-19

### Novità

- Save e Save As salvano i tag colore, numerici e testuali per singola voce, anche cambiando gruppo e riaprendo il JSON. I file precedenti e i metadati personalizzati restano compatibili.

## [0.8.0](https://github.com/erathaowl/idiff/tree/v0.8.0) - 2026-12-19

### Novità

- **Media List** permette di combinare cinque colori, numeri da Ctrl+1 a Ctrl+9 ed etichette di testo. Il filtro conserva il confronto attivo. In questa versione i tag durano fino alla chiusura dei file.

## [0.7.0](https://github.com/erathaowl/idiff/tree/v0.7.0) - 2026-12-19

### Novità

- **Histograms** e **Stacked Images** mostrano gli istogrammi delle immagini statiche e le anteprime in colonna. Puoi riordinare, comprimere e ridimensionare i pannelli dell’Inspector senza cambiare confronto.

## [0.6.0](https://github.com/erathaowl/idiff/tree/v0.6.0) - 2026-12-19

### Novità

- **Pairwise** mantiene fisso il riferimento. Fai clic sul nome o sulla casella per sostituire il candidato, sul riferimento per rimuovere il candidato. Con **Mark as Reference** sul candidato inverti i ruoli. L’opzione resta attiva fra sessioni.
- Le build Windows incorporano la versione in `idiff.exe` e includono nello ZIP le DLL e gli strumenti MCP.

### Modifiche

- La pubblicazione dei pacchetti Windows e macOS riusa i test Linux, macOS e Windows. L’avvio manuale permette di compilare e provare gli archivi senza pubblicarli.

### Correzioni

- **Mark as Reference** funziona anche sulla riga scelta automaticamente e già contrassegnata da `[Ref]`.

## [0.5.0] - 2026-12-05

### Novità

- **idiffctl** controlla una finestra dalla shell con la sola libreria standard di Python 3. Ogni comando produce JSON e distingue gli errori con codici di uscita. `open` avvia idiff se necessario e `call` invoca qualsiasi metodo RPC.
- Gli agenti come CodeBuddy e pi possono leggere [SKILL.md](tools/idiffctl/SKILL-it.md) tramite un collegamento simbolico a `tools/idiffctl/` nella cartella delle skill.
- `metrics.compare` restituisce PSNR, SSIM e MSE rispetto al riferimento. `pixel.sample` legge le coordinate native, come nel pannello Pixel.
- Le operazioni RPC sulla singola voce e `selection.set` accettano anche percorsi, che restano stabili quando cambiano gli indici.
- MCP aggiunge `set_group_mode`, `metrics_compare` e `pixel_sample` e accetta percorsi per le operazioni su singole voci.
- La [guida al formato JSON](docs/comparison-config-format-it.md) descrive schema, alias e risoluzione locale degli URL per chi genera configurazioni.

### Modifiche

- Per gli agenti con shell si consiglia idiffctl. Il server MCP resta in manutenzione per i client che usano solo MCP.
- `idiff_client.py` passa da `tools/idiff-mcp/` a `tools/idiffctl/`. Il server MCP lo importa dalla nuova posizione.

### Correzioni

- MCP segnala come errori le chiamate fallite, anche quando manca un’istanza attiva.

## [0.4.1] - 2026-09-20

### Novità

- Il rendering a riquadri divide le immagini ad alta risoluzione per rispettare i limiti delle texture SDL.
- **Save Viewport** esporta la porzione visibile delle immagini alla scala originale.
- La finestra di apertura include le estensioni HEIF e AVIF.

### Correzioni

- Le build Windows includono dav1d per decodificare AVIF con FFmpeg 8.
- `view.screenshot` applica il parametro `slider` all’esportazione.
- Dopo un cambio di layout nello stesso batch, `view.screenshot` usa la geometria aggiornata.

## [0.4.0] - 2026-08-06

### Novità

- La cache dei pixel decodifica i file su richiesta e libera i dati usati meno di recente quando supera il limite.
- **Group by Folder** organizza i file per cartella tramite `GroupMode`.
- La barra spaziatrice avvia e sospende la riproduzione. Le frecce sinistra e destra cambiano fotogramma.
- **File → Restart (Reload Media)** conserva l’elenco dei file per riaprirli al riavvio.
- Per i confronti JSON idiff cerca prima le copie locali e scarica i file mancanti.
- Le righe dell’elenco indicano la cartella di provenienza.
- **Properties** mostra le proprietà di ogni immagine selezionata.
- Il test di avvio usa `--smoke` senza schermo.
- CMake supporta il generatore Xcode.

### Modifiche

- La dicitura “media” sostituisce “images” nei menu e nei pannelli.
- L’attesa del ciclo principale passa a 500 ms sia in pausa sia con la finestra ridotta a icona.
- La scala di rendering SDL viene aggiornata a ogni fotogramma.

### Rimozioni

- Rimossi la super-risoluzione, SRInferEngine e il processo SeedVR2.
- Eliminata la preparazione della cache resa superflua dalla ricerca locale.
- Rimossi il test HEIF a più riquadri legato a un file di esempio e il relativo codice CMake.

### Correzioni

- Risolto il blocco all’uscita durante la chiusura dei descrittori kqueue di FileWatcher.
- Corretto l’intervallo di `std::clamp` quando l’etichetta supera lo spazio disponibile.
- Corretta l’integrazione del manifest UTF-8 per evitare LNK1220 con MSVC.
- Risolto l’accesso a un puntatore nullo al primo avvio in modalità ByFolder.

## [0.3.2] - 2026-06-23

### Novità

- Il ciclo principale attende eventi quando la finestra è inattiva, riducendo il consumo di CPU.
- Incluso il profilo sRGB IEC 61966-2.1.

### Correzioni

- Il caricatore ImageMagick visualizza correttamente i colori dei JPEG CMYK.
- Corretto il campionamento dei pixel nei video anamorfici.

## [0.3.1] - 2026-06-18

### Novità

- Dieci metodi RPC estendono il controllo di vista, timeline e configurazioni. `state.get` riporta anche lo stato della vista e del fotogramma.
- In Group by Name la scelta del riferimento via RPC limita la selezione ai membri del confronto di destinazione.
- Aggiunti test di integrazione RPC per Group by Name.

### Correzioni

- HEIF e AVIF usano la pipeline video per convertire intervallo, matrice, primarie e curva di trasferimento in sRGB, anche per immagini HDR o ad ampia gamma a più riquadri.

## [0.3.0] - 2026-06-12

### Novità

- Il server JSON-RPC 2.0 espone i comandi su un socket locale.
- I primi sette metodi gestiscono libreria, selezione, modalità di vista e stato.
- Il server in `tools/idiff-mcp/` collega gli agenti via MCP e rileva il trasporto della piattaforma. Le distribuzioni macOS e Windows includono il server.
- Ogni finestra espone PID, socket ed etichetta. All’avvio idiff elimina i socket rimasti dopo un arresto anomalo.
- `library.set_comparison_reference` registra un riferimento per `file:<stem>` o `config:<name>`. Se il file manca, vale l’indice più basso.

### Modifiche

- In RPC e MCP “comparison” identifica il confronto orizzontale. I nomi diventano `library.list_comparisons`, `library.set_comparison_reference` e `comparison_references`.

## [0.2.2] - 2026-06-04

### Novità

- FFmpeg decodifica YUV420P10, YUV422P10, YUV444P10, P010 e NV16. La finestra YUV conserva matrice, primarie, intervallo e funzione di trasferimento.
- FFmpeg apre HEIC, HEIF, HIF e AVIF e ricompone le griglie con xstack.
- Il selettore YUV conserva la scelta tra BT.709, PQ e HLG.

### Modifiche

- I formati YUV adottano i nomi FFmpeg, per esempio `yuv420p`.
- LibRaw diventa una dipendenza facoltativa rilevata sul sistema.

### Correzioni

- Il manifest UTF-8 risolve gli arresti con percorsi non ASCII su Windows.
- Corretta la compilazione Linux in CI con una versione di FFmpeg adeguata al posto della 6.x di Ubuntu.

## [0.2.1] - 2026-05-28

### Novità

- La scheda Pixel dell’Inspector campiona tutte le immagini selezionate.
- **Reload** e **Reload All** ricaricano i file dal menu contestuale.
- **Mark as Reference** imposta il riferimento dal menu contestuale.
- Durante lo scorrimento della timeline compare l’anteprima del fotogramma chiave.
- La conversione dei colori video usa il filtro vf_scale.
- Windows rileva le modifiche ai file tramite eventi.
- La barra di stato indica il formato dei valori dei pixel.

### Modifiche

- Riorganizzati i test di confronto, metriche e gestione delle immagini.
- La versione minima di FFmpeg scende a 8.0. libavfilter resta obbligatoria.

### Correzioni

- Corretti i mezzitoni HLG troppo chiari sugli schermi SDR.
- La ricarica dei video mostra il contenuto aggiornato dopo la sostituzione del file.
- Risolto un accesso a memoria liberata al rinnovo del monitoraggio in entrambi i backend di FileWatcher.
- Rimosso il blocco di inotify in attesa sulla pipe di risveglio.
- La vista Diff si aggiorna dopo il riordino delle immagini.

## [0.2.0] - 2026-05-24

### Novità

- `VideoDecoder` e `VideoFileSource` introducono la decodifica video.
- Un modulo comune centralizza la conversione da CV_16U a CV_8U.
- LibRaw rispetta Keep16Bit per i RAW a 16 bit.
- Le proprietà includono `source_bit_depth` per indicare la profondità di origine.
- La barra di stato visualizza i pixel CV_32F.
- Le procedure CI e di rilascio includono le librerie FFmpeg.
- Il file di esclusioni LeakSanitizer filtra i falsi positivi.

### Correzioni

- Corretto il rendering delle immagini a 16 bit per canale.
- L’istogramma normalizza a 8 bit i dati a 16 bit prima del calcolo.

## [0.1.1] - 2026-05-13

### Novità

- **Remove Selected** e **Remove All** rimuovono le voci dal menu contestuale.
- Il menu permette di selezionare tutto, solo la voce corrente, invertire o annullare la selezione.
- `ENABLE_SANITIZERS` abilita ASAN e UBSAN per impostazione predefinita in Debug e compila Catch2 dai sorgenti per garantire la compatibilità ABI.

### Correzioni

- Aggiunto l’include `<string>` a timeline_model.h.
- Corretta la cattura della lambda nel test del logger.
- Corretto il blocco dei file nel test del logger su Windows.

## [0.1.0] - 2026-05-12

### Novità

- Tieni premuto M e trascina con il pulsante sinistro per misurare rettangoli in pixel nativi. Le misure restano associate alla voce. Rimuovile con la x o cancellale dalla barra.
- Ctrl e trascinamento sinistro ingrandiscono la selezione anche con il trackpad macOS.
- Il logger strutturato scrive su console e file a rotazione con livelli configurabili.

### Modifiche

- La mappa Diff confronta il solo canale scelto fra R, G, B, Alpha, Y, U e V.

### Riorganizzazione del codice

- Separati i servizi di dominio dall’interfaccia. `AppController` coordina libreria, selezione, timeline, differenze, super-risoluzione e configurazioni. Le interfacce di stato, texture e dialoghi consentono test senza SDL o NFD. I pannelli risiedono in `src/app/ui/`.
- I test di integrazione di `AppController` coprono caricamento, rimozione, ordinamento, super-risoluzione e configurazioni con I/O simulato.
- I test del logger verificano i messaggi prodotti dalle operazioni principali.

## [0.0.8] - 2026-04-28

### Novità

- Aggiunte le viste dei canali R, G, B e alfa.
- La vista RGB mostra il colore senza alfa.
- Le immagini RGBA possono avere uno sfondo uniforme o a scacchi.
- Le modalità alfa mostrano un segnaposto per immagini prive del canale.
- Aggiunta l’icona per macOS, Windows e Linux.

### Modifiche

- Un solo comando Inspector controlla le schede del menu View.
- La dimensione dei quadrati dello sfondo si adatta alla risoluzione.
- Il README presenta le funzioni principali con schermate.
