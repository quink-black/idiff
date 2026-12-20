# idiff

[English](README.md) · [GitHub](https://github.com/erathaowl/idiff) · [Release](https://github.com/erathaowl/idiff/releases/latest) · [Actions](https://github.com/erathaowl/idiff/actions) · [Upstream](https://github.com/quink-black/idiff)

Confronta immagini e fotogrammi con [idiff 0.8.1](https://github.com/erathaowl/idiff/releases/tag/v0.8.1). Estrai tutto lo [ZIP Windows x64](https://github.com/erathaowl/idiff/releases/download/v0.8.1/idiff-v0.8.1-windows.zip) e avvia `idiff.exe` accanto alle DLL. Su macOS apri il [DMG](https://github.com/erathaowl/idiff/releases/download/v0.8.1/idiff-v0.8.1-macos.dmg) oppure estrai lo [ZIP](https://github.com/erathaowl/idiff/releases/download/v0.8.1/idiff-v0.8.1-macos.zip). Su Linux compila dai sorgenti.

[Comparison JSON](docs/comparison-config-format-it.md) · [CLI](tools/idiffctl/README-it.md) · [RPC](docs/rpc-design-it.md) · [MCP](tools/idiff-mcp/README-it.md) · [Bridge](tools/idiff-bridge/README-it.md) · [Changelog](CHANGELOG-it.md)

## Primo confronto

Trascina due file nella finestra o usa **File → Open Media...**. Scegli **Media List → No Grouping** per confrontare nomi diversi. Spunta entrambe le righe, fai clic destro sull’originale e scegli **Mark as Reference**. Trascina il divisore in Overlay, poi passa a Diff per localizzare le differenze. Da **View** puoi riaprire i pannelli nascosti.

![Media List, Viewport, Inspector](resource/img.png)

Trascina una riga per riordinarla. Usa Maiusc+clic sul nome per un intervallo. Con il clic destro trovi, dove applicabili, **Select All**, **Select Only This**, **Select Group**, **Invert Selection** e **Unselect All**. **Remove**, **Remove Selected** e **Remove All** scaricano le voci dalla memoria lasciando intatti i file sul disco.

## Modalità di confronto

- **Split** affianca i file e adatta le risoluzioni diverse con Nearest, Bilinear, Bicubic o Lanczos.
- **Overlay** sovrappone il riferimento alla candidata. Trascina il divisore per passare da una all’altra.
- **Diff** calcola una mappa delle differenze per ogni coppia con il riferimento. Le tavolozze sono Gray, Inferno, Viridis e Coolwarm.

Il riferimento **Ref** iniziale è la prima riga selezionata in ordine di elenco. **Mark as Reference** lo fissa senza spostare la riga. **Group by Name** raggruppa i nomi senza estensione anche in cartelle diverse. **Group by Folder** usa la cartella di appartenenza. **No Grouping** consente la selezione libera.

### Operazioni sui file locali

Con il clic destro agisci sul file della riga, indipendentemente dalla selezione. **Show in File Explorer** lo evidenzia in Esplora file su Windows o nel Finder su macOS. Su Linux usa FileManager1 e, se non disponibile, apre la cartella con `xdg-open`. **Save As...** propone il nome originale e copia il file senza modificarne il contenuto. La sovrascrittura richiede conferma. La copia non viene aggiunta all’elenco. Le due operazioni non usano file in cache provenienti da URL né fotogrammi decodificati.

### Pairwise mode

Con il focus su **Media List**, **↑** e **↓** sostituiscono la candidata nell’ordine visibile, saltando le righe filtrate. Si fermano agli estremi senza caricare altri gruppi della configurazione. Quando raggiungi **Ref**, resta visibile solo il riferimento.

Fissa Ref e attiva **Pairwise mode**. Fai clic su un nome o una casella, anche in un altro gruppo dell’elenco, per sostituire la candidata. Un altro clic sulla stessa candidata mantiene la coppia. Fai clic su Ref per vederla da sola. Se imposti la candidata come Ref, i ruoli si scambiano.

All’attivazione idiff conserva Ref e la prima altra immagine selezionata. Con selezione vuota parte dal primo clic. **Select Group** o il selettore JSON richiamano i riferimenti dei gruppi. Quando disattivi Pairwise, la coppia resta selezionata e puoi aggiungere altre immagini. L’opzione è inizialmente disattivata e idiff la ricorda tra le sessioni.

![Overlay](resource/overlay.png)

In **Overlay** scegli **Vertical** (predefinito), **Horizontal** o **Free**. In Free trascina il campo dell’angolo o usa Ctrl+clic per digitare i gradi in senso orario dalla verticale (90° è orizzontale). Trascina il divisore per spostarlo. Alt+trascinamento lo ruota attorno al punto medio; aggiungi Maiusc per scatti di 15°. **Center** o un doppio clic sul divisore lo centrano senza cambiare angolo, zoom o inquadratura. **Swap** scambia solo i lati visibili, senza modificare selezione, riferimento o ordine Pairwise. Le impostazioni restano attive durante la sessione anche cambiando modalità o candidata.

**Save...** esporta la porzione visibile alla scala della sorgente, con i lati correnti e una linea sottile, senza maniglie o controlli. I metodi RPC `view.set_mode` e `view.screenshot` accettano `slider`, `orientation`, `angle` e `swapped`; vedi il [riferimento RPC](docs/rpc-design-it.md).
![Diff](resource/diff.png)

### Tag e filtri

Fai clic destro sul file in **Media List** e scegli **Tags**. Puoi combinare rosa, ocra, verde acqua, blu e viola con i numeri da 1 a 9 e più etichette di testo. Scrivi un’etichetta e premi Invio o **Add**. Togli la spunta per rimuoverla oppure usa **Clear tags**. Da **Ctrl+1** a **Ctrl+9** attivi o disattivi il numero sulle righe selezionate che soddisfano il filtro. In Pairwise la scorciatoia agisce sulla candidata, se presente.

I cinque colori appaiono come punti. I numeri hanno colori fissi e le etichette ricevono un colore stabile in base al testo, distinguendo maiuscole e minuscole. I tag appaiono sotto il nome per impostazione predefinita. **Compact** mette i punti prima del nome e gli altri tag dopo. **Expand** ripristina la seconda riga. Passa il puntatore sulla riga per leggere i dettagli troncati. L’app salva la preferenza in `panel.compact_tags`, non nel JSON di confronto.

**Tags → Clear** offre **Clear All Numeric**, **Clear All Colors**, **Clear All Texts** e **Clear All**. Conferma con **Clear** o annulla con **Cancel**. A differenza di **Clear tags** sulla singola riga, il comando coinvolge tutti i media, comprese le righe filtrate e i gruppi non attivi della configurazione. Le altre categorie restano invariate. Salva esplicitamente la configurazione.

**Filters** mostra le righe con almeno uno dei tag spuntati (OR). **Reset** azzera il filtro. Il confronto e la selezione restano attivi. **Remove Selected** coinvolge anche le righe selezionate nascoste. I tag sui file aperti direttamente durano fino alla rimozione o alla chiusura. Ordinamento e ricaricamento li conservano.

### Comparison Config

Salva questo esempio in `comparison.json` accanto ai file `a.png` e `b.png`. Trascinalo nella finestra o usa **File → Open Comparison Config...**. Passa da un gruppo all’altro con il selettore, **Prev** e **Next**. idiff precarica i gruppi vicini e tiene separati i tag delle singole voci anche se puntano allo stesso file.

```json
{"groups":[{"name":"Example","items":[
  {"url":"a.png","title":"原图","tags":{"colors":["rose","blue"],"numbers":[1,3],"labels":["approved"]}},
  {"url":"b.png","title":"Candidate"}
]}]}
```

**File → Save Comparison Config** salva tutti i gruppi. **Save Comparison Config As...** cambia la destinazione dei salvataggi successivi. Salva manualmente prima di chiudere, riavviare o aprire un’altra configurazione. I comandi richiedono un JSON aperto ed escludono i file estranei aggiunti in seguito. I percorsi restano invariati. Conserva la stessa struttura delle cartelle relative. La [guida al formato](docs/comparison-config-format-it.md) descrive i campi facoltativi, i metadati preservati e le varianti compatibili.

### Reveal

Seleziona un’immagine per esaminarne i dettagli poco visibili. Reveal sottrae uno sfondo sfocato. Prova **Luma** con raggio 30 px e guadagno 40×. Aumenta il raggio (2–200 px) per mostrare strutture più ampie o il guadagno (1–200×) per amplificare piccole variazioni. Per artefatti cromatici usa Red, Green, Blue, Chroma R-G, Chroma B-Y o `Lab a*/b*`.

**Smooth** attenua la grana. **Local** normalizza il residuo in base all’intensità locale (10–400 px). Gray e Coolwarm mantengono il segno del residuo. Inferno e Viridis mostrano l’intensità.

### Comandi di Viewport e Inspector

| Comando | Utilizzo |
|---|---|
| Split | Auto, Row, Col o NxM. Imposta le colonne con C. Per distinguere i bordi dei pixel scegli Nearest in Upscale. |
| Diff | Regola Amp da 1× a 50×. Verifica il canale selezionato prima di interpretare gli scarti cromatici. |
| Sfondo | Black, White, Red, Green, Blue, Dark Checker, Light Checker. Controlla i bordi trasparenti su due sfondi. |
| Properties | Verifica dimensioni, profondità, formato e profilo disponibile per ogni elemento selezionato. |
| Pixel | Maiusc+clic o P fissa un campione sotto il puntatore. Inserisci X/Y e premi Add, modifica le coordinate, elimina con x o usa Clear. Scegli RGB/YUV dove disponibile. |
| Metrics | Compute Metrics confronta ogni candidata con Ref. A parità di dimensioni e formato, MSE più basso e PSNR/SSIM più alti indicano maggiore somiglianza. |
| Statistics | Usa Compute All per tutte le voci o Compute per una. Show Histogram mostra l’istogramma delle immagini statiche. |
| Measurements | Tieni premuto M e trascina con il tasto sinistro per disegnare un rettangolo. Passaci sopra e premi x per eliminarlo, oppure usa Clear Measurements. |
| Zoom | Rotella o +/−, 1:1 per i pixel reali. Trascina con il tasto destro o Ctrl+sinistro per ingrandire un rettangolo. Esc annulla il rettangolo in corso. Trascina per spostare la vista. |

### GIF, video e YUV grezzo

Trascina la timeline per l’anteprima sui fotogrammi chiave e rilascia per il fotogramma preciso. Imposta da 1 a 120 fps. Regola gli offset delle singole voci per allineare i filmati. Per due fotogrammi consecutivi della stessa animazione usa il clic destro e **Duplicate for Frame Compare**. La seconda voce anticipa di un fotogramma e si ferma all’ultimo. Le GIF animate richiedono FFmpeg o ImageMagick. Senza entrambi si apre solo il primo fotogramma.

Per YUV grezzo specifica larghezza e altezza effettive. Per correggerle usa il clic destro e **Edit YUV parameters...**. Scegli un formato predefinito o **Custom...** con il nome FFmpeg. Usa intervallo, matrice, primarie e curva di trasferimento dell’encoder per evitare livelli e colori errati.

- Pixel format: `yuv420p`, `yuv422p`, `yuv444p`, `yuv420p10le`, `yuv422p10le`, `yuv444p10le`, `nv12`, `nv21`, `p010le`.
- Color range: Limited/TV, Full/PC.
- Color matrix: BT.601, BT.709, BT.2020 NCL.
- Color primaries: BT.601, BT.709, BT.2020.
- Transfer: BT.709/SDR, sRGB, PQ/ST 2084, HLG.

### Impostazioni e ricaricamento

**View → Image Loader** permette di scegliere tra OpenCV e ImageMagick, se compilati, e ricarica le immagini al cambio. Per HEIF/AVIF idiff prova in ordine FFmpeg, ImageMagick e OpenCV. **File → Restart (Reload Media)** riapre i percorsi al riavvio. Salva prima le modifiche al JSON. Se un file cambia, scegli Reload o Ignore.

Trovi `settings.txt` in `$XDG_CONFIG_HOME/idiff` (predefinito `~/.config/idiff`), `~/Library/Application Support/idiff` o `%APPDATA%/idiff`. Chiudi idiff prima di modificarlo. I limiti iniziali per immagini conservate, fotogrammi per decoder e tasselli GPU sono `cache.cpu_mib=2048`, `cache.frame_mib=512` e `cache.gpu_tile_mib=512`. Prima di avviare idiff, scegli la soglia per la console con `IDIFF_LOG_LEVEL` (`trace`, `debug`, `info` predefinito, `warn`, `error` o `off`). Con `IDIFF_LOG_FILE` imposti il percorso del log. Esegui `idiff --smoke` per inizializzare l’app e uscire subito.

### Istogrammi e anteprime

**Histograms** mostra la distribuzione RGB a 256 intervalli dei pixel originali delle immagini statiche. I grafici si aggiornano alla ricarica. **Stacked Images** adatta separatamente le anteprime, inclusi i fotogrammi video, indipendentemente dallo zoom. Fai clic sui titoli per comprimere, trascinali per riordinare o sposta il bordo inferiore per ridimensionare. Le due viste condividono l’ordine finché cambia il numero di elementi selezionati. Sostituire la candidata in Pairwise mantiene la disposizione. idiff ricorda il pannello Inspector scelto.

Statistics riporta media, deviazione standard, estremi e varianza per canale. I risultati vengono conservati in cache. Pixel confronta campioni RGB e RGBA e mostra gli scarti per canale solo per tipi compatibili.

### Formati e canali

Apri immagini PNG, JPEG, WebP, TIFF e BMP. Per i RAW fotografici serve LibRaw. HEIF e AVIF usano FFmpeg 8+ o ImageMagick con il supporto appropriato. FFmpeg gestisce anche MP4, MKV, MOV, il video anamorfico e la conversione HDR a 10 bit verso sRGB. Un JSON può indicare URL HTTP/HTTPS con cache su disco.

Da Channel scegli All, RGB senza trasparenza, R, G, B, Alpha (Gray), Alpha Contour, Y, U e V. Per V usa il menu. **Ruler** mostra le coordinate e **Grid** sovrappone una griglia. **Save...** esporta la regione visibile di Split, Overlay, Diff o Reveal in PNG o JPEG alla scala dell’immagine. Usa Fit prima di esportare l’intera inquadratura.

![Alpha](resource/alpha.png)
![Alpha (Gray)](resource/alpha-gray.png)
![Grid](resource/grid.png)

## Avvio e scorciatoie

```bash
./build/src/app/idiff
./build/src/app/idiff image_a.png image_b.png
./build/src/app/idiff comparison.json
```

| Tasti | Effetto |
|---|---|
| Ctrl+O | Apri file multimediali |
| Ctrl+S | Esporta la vista. Per il JSON usa File → Save Comparison Config |
| F5 | Ricarica tutti i file. Per uno solo usa Reload dal menu contestuale |
| 0, Ctrl+0, F, doppio clic | Adatta alla vista. Il doppio clic sul divisore di Overlay lo centra. |
| Ctrl+1 … Ctrl+9 | Attiva o disattiva il flag numerico |
| 1 … 9 | Tutti, RGB, R, G, B, alfa in grigio, contorno alfa, Y, U |
| Spazio, ←, → | Riproduci o metti in pausa, arretra o avanza di un fotogramma |
| `[` e `]` | Gruppo JSON precedente e successivo |
| Esc | Annulla il rettangolo di misura o zoom in corso |

## Automazione

Ogni finestra espone JSON-RPC 2.0 su `/tmp/idiff-<pid>.sock` in ambiente POSIX o `\\.\pipe\idiff-<pid>` su Windows. Usa `IDIFF_PID` per scegliere l’istanza. [idiffctl](tools/idiffctl/README-it.md) permette di caricare file, selezionare voci, misurare ed esportare la vista. Avvia il [server MCP](tools/idiff-mcp/README-it.md) dal clone perché negli archivi 0.8.1 manca il client condiviso.

### Azioni

Su Linux e macOS crea `actions.json` accanto a `settings.txt`. Esempio per Linux:

```json
{"actions":[{"label":"Open folder","command":["xdg-open","."],"key":"ctrl+shift+o"}]}
```

Ogni comando riceve un vettore di argomenti senza shell e la variabile `IDIFF_PID` della finestra. Per `key` combina facoltativamente ctrl, alt e shift con una lettera, una cifra o f1–f12. Evita le scorciatoie già assegnate. La barra di stato segnala gli errori. Il metodo `actions.set` aggiunge pulsanti di sessione. L’avvio di comandi esterni non è disponibile su Windows.

## Compilazione

Clona il [fork](https://github.com/erathaowl/idiff) ed esegui i comandi dalla radice. Servono CMake 3.20+, compilatore C++17, SDL2 e OpenCV con imgcodecs e il modulo quality di contrib. FetchContent richiede accesso alla rete. Installa curl per i file remoti.

```bash
git clone https://github.com/erathaowl/idiff.git
cd idiff
```

### Linux (Debian / Ubuntu)

```bash
sudo apt install build-essential cmake git pkg-config curl libopencv-dev libopencv-contrib-dev libgtk-3-dev libsdl2-dev libraw-dev libmagick++-dev ffmpeg
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DIDIFF_WITH_FFMPEG=OFF
cmake --build build --parallel
```

Il profilo Linux della CI disattiva le librerie FFmpeg. Per il video installa i pacchetti di sviluppo FFmpeg 8+ e imposta `-DIDIFF_WITH_FFMPEG=ON`. Il comando ffmpeg serve separatamente a generare i file di test.

### macOS

```bash
brew install cmake pkg-config opencv libraw sdl2 imagemagick ffmpeg
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
open build/src/app/idiff.app
```

### Windows x64 (PowerShell, MSVC + vcpkg)

```powershell
$env:VCPKG_ROOT = "C:\vcpkg"
cmake -S . -B build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build --config Release
.\build\src\app\Release\idiff.exe
```

Windows richiede il runtime Visual C++ x64. Consulta il [manifesto](vcpkg.json) e la [CI](.github/workflows/ci.yml) per le dipendenze precompilate delle release.

### Opzioni e test

- `IDIFF_WITH_FFMPEG`, `IDIFF_WITH_LIBRAW`, `IDIFF_WITH_IMAGEMAGICK`: AUTO rileva i componenti disponibili, ON li richiede e OFF li esclude. LibRaw legge i RAW fotografici. ImageMagick estende i formati e il supporto ICC.
- `IDIFF_BUILD_TESTS=ON` abilita Catch2. `ENABLE_SANITIZERS` è attivo in Debug e disattivato in Release per impostazione iniziale. `IDIFF_VERSION` indica la versione in fase di configurazione.

```bash
ctest --test-dir build -C Release --output-on-failure --no-tests=error
```

[Build](https://github.com/erathaowl/idiff/actions/workflows/ci.yml) esegue i test su Linux, macOS e Windows. [Release](https://github.com/erathaowl/idiff/actions/workflows/release.yml) accetta X.Y.Z per una prova. La casella **Publish a GitHub Release** o il push di un tag di versione avvia la pubblicazione dopo i test. La release contiene lo ZIP Windows e ZIP/DMG macOS.

[Claude Code](CLAUDE-it.md) · [CodeBuddy](CODEBUDDY-it.md) · [MIT](LICENSE)
