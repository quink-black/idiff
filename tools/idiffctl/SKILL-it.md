---
name: idiffctl
description: Guida italiana per controllare idiff dalla shell, leggere la vista, confrontare immagini e fotogrammi ed esportare il risultato.
---

# idiffctl

[English](SKILL.md) · [idiff](../../README-it.md) · [GitHub](https://github.com/erathaowl/idiff)

Esegui `idiffctl.py` dalla cartella dello strumento o con percorso assoluto. Gli esempi seguenti partono da `tools/idiffctl`. Ogni modifica appare subito nella GUI. Il client scrive JSON su stdout e diagnostica su stderr.

## Procedura

1. Leggi `state --brief` per vedere selezione, riferimento, vista e conteggio. `state` elenca anche le voci. Con più finestre usa `instances`, identifica il PID e specifica `--pid PID`.
2. Usa `open` per aprire o avviare. `open --new` isola il lavoro dalla sessione attiva. Scegli percorsi univoci o indici aggiornati dopo caricamenti e rimozioni.
3. Per domande numeriche limita `metrics` e `sample` alle voci utili. Richiedi `shot` se serve valutare visivamente il risultato. Queste operazioni impegnano il thread grafico.

```bash
./idiffctl.py open a.png b.png
./idiffctl.py view --group-mode none
./idiffctl.py select a.png b.png
./idiffctl.py ref a.png
./idiffctl.py view --mode overlay --slider 0.3
./idiffctl.py metrics --ref a.png b.png
./idiffctl.py sample 120 80
./idiffctl.py view --channel y --zoom 4 --pan-x 100 --pan-y 50
./idiffctl.py view --mode reveal --radius 30 --gain 40 --normalize --reveal-channel chroma_rg
./idiffctl.py shot out.png --mode reveal
```

La normalizzazione locale permette di vedere dettagli su superfici uniformi e zone con trama. Per le metriche verifica dimensioni e formato. A parità perfetta PSNR vale null. Le coordinate dei campioni sono native. Vedi [comandi e opzioni](README-it.md).

## Chiamate dirette

```bash
./idiffctl.py call comparison_config.load '{"path":"/data/cmp.json"}'
./idiffctl.py state
./idiffctl.py call comparison_config.switch_group '{"group_index":2}'
./idiffctl.py call timeline.set_frame_offset '{"path":"/data/b.yuv","offset":-2}'
./idiffctl.py call library.list_comparisons
./idiffctl.py call library.set_loader_backend '{"backend":"opencv"}'
```

Verifica i file del primo gruppo dopo il caricamento. Usa la GUI per salvare il JSON. Consulta lo [schema RPC](../../docs/rpc-design-it.md).

## Fotogrammi consecutivi

```bash
./idiffctl.py open --new anim.gif
./idiffctl.py call library.duplicate '{"index":0,"frame_offset":1}'
./idiffctl.py select 0 1
./idiffctl.py frame 0
```

Continua con il PID della nuova finestra se ne esistono altre. La copia condivide il percorso e richiede un indice distinto. Il fotogramma successivo si ferma all’ultimo disponibile. Puoi anche aprire più GIF e scegliere `frame N`. Servono almeno due fotogrammi e FFmpeg o ImageMagick. Cambiare il backend delle immagini statiche non cambia il decoder GIF.

## Codici di uscita

| Codice | Significato |
|---|---|
| 0 | Richiesta completata. Verifica gli eventuali errori per voce. |
| 1 | Richiesta rifiutata. Leggi il campo indicato su stderr. |
| 2 | Sintassi errata. Usa `--help`. |
| 3 | Nessuna istanza. Avviane una con `open`. |
| 4 | Più istanze o PID assente. Controlla `instances` e scegli `--pid`. |
| 5 | Connessione fallita o timeout. Verifica lo stato prima di riprovare. |
