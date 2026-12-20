# Formato JSON di Comparison Config

[中文](comparison-config-format.md) · [idiff](../README-it.md) · [GitHub](https://github.com/erathaowl/idiff)

## 1. Aprire una configurazione

Dal menu **File → Open Comparison Config...**, trascina il JSON nella finestra o avvia `idiff comparison.json`. Per automatizzare usa [idiffctl](../tools/idiffctl/README-it.md), il metodo RPC `comparison_config.load` o il tool MCP `load_comparison_config`. I gruppi partono dall’indice zero.

```bash
python3 tools/idiffctl/idiffctl.py call comparison_config.load '{"path":"/data/set/compare.json"}'
python3 tools/idiffctl/idiffctl.py state
python3 tools/idiffctl/idiffctl.py call comparison_config.switch_group '{"group_index":1}'
```

## 2. Struttura consigliata

Metti `compare.json` nella cartella che contiene `input` e `output`. Ogni gruppo descrive un confronto. Solo il percorso è obbligatorio per ciascuna immagine.

```json
{"groups":[
  {"name":"case-01","description":"Example","items":[
    {"url":"input/01.png","title":"原图"},
    {"url":"output/01.png","title":"A","description":"step 300k",
     "tags":{"colors":["rose","blue"],"numbers":[1,3],"labels":["approved"]}}
  ]},
  {"name":"case-02","items":["input/02.png","output/02.png"]}
]}
```

Scegli nomi di gruppo univoci e titoli brevi e distinti. In assenza di nome compare `Group N`. Il titolo sostituisce il nome del file. La stringa esatta `原图` identifica il riferimento iniziale. Puoi cambiare il riferimento durante la sessione con **Mark as Reference**.

### Tag e salvataggio

Ogni campo di `tags` è facoltativo. `colors` accetta `rose`, `ochre`, `teal`, `blue` e `violet`. `numbers` contiene interi da 1 a 9. `labels` contiene stringhe. Gli spazi iniziali e finali vengono rimossi e le etichette ripetute compaiono una volta. I valori fuori intervallo vengono ignorati in lettura.

Assegna le etichette dal menu contestuale **Tags** della singola riga. **Clear** nella barra dei tag agisce, dopo conferma, su tutti i gruppi in memoria. I colori automatici e la disposizione dei badge non modificano il JSON. Usa **Filters** per trovare le righe con almeno una corrispondenza. Il cambio gruppo conserva le modifiche in memoria. Più occorrenze dello stesso percorso possono avere tag distinti. **File → Save Comparison Config** salva i tag di tutti i gruppi, anche con filtri attivi. **Save Comparison Config As...** rende la copia la nuova destinazione solo dopo una scrittura riuscita. Salva esplicitamente prima di uscire, riavviare o caricare un’altra configurazione.

Il salvataggio aggiorna le voci del documento aperto. Conserva chiavi originarie, campi sconosciuti e ordine degli array. La formattazione e l’ordine delle proprietà possono cambiare. I file aggiunti separatamente restano fuori dal documento. Le preferenze di visualizzazione, il filtro e la selezione restano separati dai tag. La scrittura passa per una cartella temporanea accanto al file, quindi richiede permessi sulla cartella. In caso di errore controlla la barra di stato.

## 3. Compatibilità

| Dato | Chiavi accettate senza distinzione fra maiuscole e minuscole |
|---|---|
| Gruppi | `comparisonGroups`, `comparison_groups`, `groups`, `cases`, `sets`, `collections` |
| Nome gruppo | `name`, `title`, `label`, `id` |
| Descrizione gruppo | `description`, `desc`, `detail`, `note` |
| Voci | `images`, `items`, `pictures`, `files`, `urls`, `assets`, `photos` |
| Percorso | `url`, `src`, `href`, `link`, `path`, `image` |
| Titolo | `title`, `name`, `label`, `caption`, `tag` |
| Descrizione voce | `description`, `desc`, `detail`, `note`, `comment` |

- Un array di percorsi o voci forma un gruppo implicito. Se contiene sottoarray o oggetti con una chiave per le voci, il lettore lo interpreta come elenco di gruppi. Un oggetto radice privo dell’elenco dei gruppi vale come gruppo singolo.
- Una stringa resta tale finché si salva senza tag. Con tag diventa un oggetto con `url` e `tags`. Un campo `tags` preesistente di altro tipo resta intatto e idiff usa `idiffTags`. La chiave singolare `tag` è un alias del titolo.
- Per una mappa come `{"original":"https://example.org/a.png"}` il nome della proprietà diventa il titolo. Il lettore riconosce i prefissi http, https e file. I tag sono associati alla chiave in `idiffTagsByKey`.
- Le voci senza percorso e i gruppi vuoti vengono saltati. Se il caricamento fallisce, la configurazione precedente può restare attiva. Un codice di uscita zero di idiffctl e il conteggio dei gruppi da soli non confermano il cambio. Controlla `label` e `path` del primo gruppo con `state.get`.

## 4. Percorsi, cache e uso offline

idiff cerca prima nella cartella del JSON, poi in un massimo di tre cartelle superiori, fino alla radice. Usa il primo file regolare trovato. Per il trasporto fra macchine, conserva la struttura relativa. **Save As** lascia intatti gli URL e non copia le immagini.

### Percorsi relativi

`input/01.png` viene cercato per primo in `/data/set/input/01.png` se il JSON è in `/data/set`. Usa `/` come separatore. I prefissi `./` vengono rimossi. I segmenti interni `.` e `..`, i due punti e la barra inversa impediscono la risoluzione. I caratteri %, # e ? sono letterali. Un percorso senza schema mancante produce `file not found` e viene escluso dal caricamento. Evita percorsi assoluti o `file://` per i progetti da condividere.

### URL e copia locale

Per `https://media.example.org/sr/case/a.png?rev=1` disponi il file in `sr/case/a.png` accanto al JSON o sotto una delle radici di ricerca. Per la ricerca locale idiff rimuove schema, host, query e frammento. Decodifica ogni segmento dell’URL e sostituisce separatori, caratteri di controllo, caratteri incompatibili e segmenti punto con `_`. Per esempio `%2F` diventa `_`. Mantieni estensioni corrette e percorsi diversi per immagini diverse. Cambiare solo la query può riutilizzare lo stesso file.

In assenza della copia locale, idiff scarica tramite curl e conserva i risultati a partire dalla cartella del JSON. Può eliminare l’host e i prefissi comuni per accorciare i percorsi della cache. Un file di cache esistente e non vuoto viene riutilizzato. Per aggiornare un contenuto a URL invariato identifica la copia scaricata prima di rimuoverla. Distinguila dai file originali del progetto.

## 5. Navigazione e diagnosi

Il primo gruppo si apre in Overlay con al massimo due voci selezionate inizialmente. Con `[` e `]`, Prev e Next o il selettore passi a un altro gruppo. idiff libera le immagini precedenti, conserva i tag e prova a mantenere il numero di selezioni. Precarica in background fino a tre gruppi per lato. Se mancano file, confronta `entries` con il numero atteso e controlla la barra di stato. [RPC](rpc-design-it.md) espone caricamento e cambio gruppo. Per salvare i tag usa la GUI.

## 6. Verifica prima di distribuire

Controlla i nomi univoci, i titoli, le estensioni e il riferimento. Riapri una copia del JSON insieme alle immagini su un’altra macchina, verifica il primo e l’ultimo gruppo e ricontrolla i tag dopo un salvataggio. Per i progetti offline prova con la rete disconnessa.

## 7. Esempio minimo

```json
["a.png","b.png"]
```

Metti i due file nella stessa cartella del JSON. Per i dettagli tecnici consulta il [lettore e scrittore](../src/core/comparison_config.cpp), il [servizio dei gruppi](../src/domain/comparison_config_service.cpp) e la [cache](../src/core/url_cache.cpp).
