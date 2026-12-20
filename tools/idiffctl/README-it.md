# idiffctl

[English](README.md) · [idiff](../../README-it.md) · [GitHub](https://github.com/erathaowl/idiff)

Client Python 3.8+ per il server locale di idiff. Usa solo la libreria standard. Ogni comando produce un documento JSON su stdout e invia gli errori a stderr.

```bash
python3 tools/idiffctl/idiffctl.py open a.png b.png
python3 tools/idiffctl/idiffctl.py view --group-mode none
python3 tools/idiffctl/idiffctl.py select a.png b.png
python3 tools/idiffctl/idiffctl.py ref a.png
python3 tools/idiffctl/idiffctl.py state --brief
python3 tools/idiffctl/idiffctl.py metrics
python3 tools/idiffctl/idiffctl.py sample 120 80
python3 tools/idiffctl/idiffctl.py view --mode difference
python3 tools/idiffctl/idiffctl.py shot out.png
```

## Riferimento dei comandi

Dalla radice del clone esegui `python3 tools/idiffctl/idiffctl.py COMMAND`. In PowerShell usa `python`. Aggiungi `--help` a un comando per vedere i valori ammessi. Opzioni globali: `--pretty`, `--timeout SECONDS` (30 secondi iniziali) e `--pid PID`.

| Comando | Argomenti ed effetto |
|---|---|
| `instances` | Elenca le finestre attive. |
| `open PATH...` | Carica o avvia. `--new` apre una finestra separata, `--bin PATH` sceglie l’eseguibile e `--wait SECONDS` imposta l’attesa di avvio (20 secondi iniziali). |
| `state` | `--brief` omette l’elenco completo delle voci. |
| `load PATH...`, `rm ENTRY` | Aggiungi file o rimuovi una voce dalla libreria attiva. |
| `ref ENTRY` | Imposta il riferimento. |
| `select ENTRY...` | Sostituisci la selezione. In alternativa usa `--group ENTRY`, `--range FROM TO` o `--clear`. |
| `view` | `--mode split/overlay/difference/reveal`, `--slider 0..1`, `--orientation vertical/horizontal/free`, `--angle GRADI` (in senso orario dalla verticale), `--swapped` o `--no-swapped`, `--group-mode none/by_name/by_folder`, `--channel none/rgb/r/g/b/a/y/u/v`. Scegli un valore per opzione. |
| `view` | `--zoom 1` = 1:1, `--pan-x` e `--pan-y` in pixel dello schermo. |
| `view --mode reveal` | `--radius`, `--gain`, `--smooth` / `--no-smooth`, `--normalize` / `--no-normalize`, `--normalize-sigma`, `--palette gray/inferno/viridis/coolwarm`, `--reveal-channel luma/red/green/blue/chroma_rg/chroma_by/lab_a/lab_b`. |
| `frame N` | Vai al fotogramma N contando da zero. |
| `metrics [--ref ENTRY] [ENTRY...]` | Confronta le candidate col riferimento. Immagini identiche producono `identical=true` e `psnr=null`. |
| `sample X Y [ENTRY...]` | Leggi i pixel nelle coordinate native. Verifica gli errori per singola voce. |
| `shot PATH` | Esporta PNG o JPEG. `--mode` e le opzioni Overlay sopra indicate valgono solo per questa esportazione. |
| `call METHOD [PARAMS]` | Invia una [richiesta JSON-RPC](../../docs/rpc-design-it.md). Racchiudi il JSON tra apici e usa percorsi assoluti. |

Aggiorna gli indici con `state` dopo caricamenti, ordinamenti o rimozioni. Per i duplicati usa l’indice. Verifica i percorsi attesi dopo `comparison_config.load`. Per salvare i tag della configurazione usa la GUI.

## Convenzioni

Un ENTRY numerico è un indice. Altrimenti vale come percorso, prima letterale e poi risolto sullo stesso file. I percorsi relativi dei comandi dedicati diventano assoluti rispetto alla cartella di lavoro del client. Con più finestre la precedenza è `--pid`, poi `IDIFF_PID`, poi l’unica istanza disponibile. Trovi `idiff:<pid>` nella finestra.

`open` cerca nell’ordine `--bin`, `IDIFF_BIN`, `idiff` nel PATH, `idiff.app` in /Applications o ~/Applications su macOS e infine `build/src/app` del clone.

## Codici di uscita

| Codice | Significato |
|---|---|
| 0 | Richiesta completata. Verifica gli eventuali errori per voce. |
| 1 | Richiesta rifiutata. Leggi il campo indicato su stderr. |
| 2 | Sintassi errata. Usa `--help`. |
| 3 | Nessuna istanza. Avviane una con `open`. |
| 4 | Più istanze o PID assente. Controlla `instances` e scegli `--pid`. |
| 5 | Connessione fallita o timeout. Verifica lo stato prima di riprovare. |

## Integrazione e test

[SKILL-it.md](SKILL-it.md) descrive il flusso per agenti. Il file di ingresso resta [SKILL.md](SKILL.md). Per installarlo crea il collegamento nella cartella del tuo agente, dalla radice del clone.

```bash
ln -s "$PWD/tools/idiffctl" ~/.codebuddy/skills/idiffctl
ln -s "$PWD/tools/idiffctl" ~/.pi/agent/skills/idiffctl
```

[idiff_client.py](idiff_client.py) gestisce trasporto e ricerca delle istanze anche per MCP. [idiffctl.py](idiffctl.py) implementa la CLI. Su POSIX esegui `python3 -m unittest test_idiffctl` da questa cartella per provare i server simulati di [test_idiffctl.py](test_idiffctl.py).
