# CodeBuddy · guida al repository

[English](CODEBUDDY.md) · [idiff](README-it.md) · [GitHub](https://github.com/erathaowl/idiff)

Per individuare il modulo da modificare parti dai target e dai flussi descritti qui. Vedi anche [Claude Code](CLAUDE-it.md).

## Manutenzione del fork · 0.8.1

[Build](https://github.com/erathaowl/idiff/actions/workflows/ci.yml) · [Release](https://github.com/erathaowl/idiff/actions/workflows/release.yml) · [JSON](docs/comparison-config-format-it.md) · [RPC](docs/rpc-design-it.md) · [CLI](tools/idiffctl/README-it.md) · [Bridge](tools/idiff-bridge/README-it.md) · [MCP](tools/idiff-mcp/README-it.md) · [Changelog](CHANGELOG-it.md)

- [AppController](src/app/controller.cpp) gestisce le selezioni, Pairwise e i tag numerici. [Media List](src/app/ui/image_list.cpp) applica il filtro OR mantenendo gli indici. In Pairwise le frecce ricavano la posizione dalla selezione e riusano il callback del clic. La cancellazione globale aggiorna i tag delle righe caricate e di tutti i gruppi in memoria. `panel.compact_tags` è disattivato per impostazione predefinita in [AppSettings](src/app/settings.h); i colori automatici non vengono serializzati.
- [ComparisonConfigService](src/domain/comparison_config_service.cpp) conserva le modifiche dei gruppi. Lo [scrittore JSON](src/core/comparison_config.cpp) usa il puntatore JSON al gruppo e la posizione originale della voce. Prova alias, voci saltate, URL ripetuti, rimozioni, errori di Salva con nome e metadati sconosciuti.
- [Inspector](src/app/ui/inspector.cpp) condivide la disposizione fra Histograms e Stacked Images. Prova immagini statiche, video e sostituzione della candidata. [Viewport](src/app/ui/viewport_panel.cpp) ed [esportazione](src/app/screenshot_composer.cpp) gestiscono Split, Overlay, Diff e Reveal.
- Distingui le funzioni esclusive della GUI dai metodi RPC documentati. Il server MCP importa il client dalla cartella adiacente `tools/idiffctl`. Verifica entrambe le cartelle nei pacchetti.

## Compilazione e prove

Dalla radice del clone usa le [istruzioni di installazione](README-it.md) per il sistema operativo. Questi esempi usano un generatore a configurazione singola.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/tests/idiff_tests --list-tests
./build/tests/idiff_tests "[tags]"
cmake -S . -B build-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug --parallel
```

Su Linux avvia `./build/src/app/idiff a.png b.png`. Su macOS usa `open build/src/app/idiff.app`. Con Visual Studio indica `--config Release` durante la build e `-C Release` in CTest.

| Opzione CMake | Valori e funzione |
|---|---|
| `IDIFF_WITH_IMAGEMAGICK` | AUTO, ON, OFF. Magick++ 7+ per le immagini e i profili ICC |
| `IDIFF_WITH_FFMPEG` | AUTO, ON, OFF. FFmpeg 8+ per video, YUV, HEIF e AVIF |
| `IDIFF_WITH_LIBRAW` | AUTO, ON, OFF. RAW fotografici |
| `ENABLE_SANITIZERS` | Attiva in Debug, disattiva in Release. ASan e, dove previsto, UBSan |
| `IDIFF_BUILD_TESTS` | ON include i test Catch2 v3 |
| `IDIFF_VERSION` | Versione impostata in fase di configurazione |

I tre backend partono in AUTO. ON richiede la dipendenza e OFF la esclude. FetchContent recupera le dipendenze previste dai file CMake, fra cui ImGui, Catch2, NFD, nlohmann/json e Asio. Il rilevamento dei decoder opzionali dipende dalle librerie installate.

## Architettura

| Target | Compito |
|---|---|
| `idiff_util` | Logger su console e file a rotazione |
| `idiff_core` | Immagini, sorgenti, elaborazione, metriche, gestione dei file, cache URL, configurazioni e decoder |
| `idiff_domain` | ImageLibrary, SelectionModel, TimelineModel, DiffService, ComparisonConfigService, GroupKey e LazyLoadCache |
| `idiff_rpc` | Dispatcher JSON-RPC 2.0 e trasporto Asio su socket Unix o named pipe Windows |
| `idiff` | App, AppController, Viewport, pannelli Dear ImGui, rendering SDL2 e metodi RPC |
| `idiff_tests` | Test unitari e di integrazione |

`AppController` coordina i servizi. `IStatusReporter` separa i messaggi, `ITextureUploader` il caricamento delle texture SDL e `IFileDialog` i dialoghi nativi. Per i test usa le implementazioni simulate. Le dipendenze concrete della GUI restano nel livello applicativo.

`Image` incapsula `cv::Mat` tramite PIMPL. Controlla `impl_` prima dell’accesso e verifica anche gli oggetti dopo uno spostamento. `ImageLoader` usa ImageMagick o OpenCV per le immagini statiche. FFmpeg gestisce i formati video e può decodificare HEIF/AVIF. LibRaw gestisce le fotocamere.

`ImageFileSource`, `YuvRawSource` e `VideoFileSource` implementano `MediaSource`. Il caricamento prepara una `ImageEntry` con sorgente, dati decodificabili e texture. `ImageLibrary` possiede le voci e restituisce la mappa degli indici quando cambiano ordine. `SelectionModel` conserva gli indici selezionati e il riferimento. `DiffService::mark_dirty()` invalida il risultato, `update()` lo ricalcola quando serve. La cache LRU conserva i pixel delle voci deselezionate entro i limiti impostati. `UrlCache` cerca prima i file locali, scarica con curl e precarica i gruppi vicini.

### Automazione

La GUI e il server JSON-RPC usano lo stesso stato. `RpcServer::drain()` esegue le richieste sul thread principale. Consulta il [protocollo](docs/rpc-design-it.md) prima di intervenire sul server, sui parametri o sui client. Usa idiffctl per la shell, MCP per client compatibili e il bridge per adattare i servizi esterni.

### Test e piattaforme

I test in [tests](tests/) seguono i moduli sorgente. CTest registra i casi Catch2, `idiff_smoke_launch` avvia il binario con `--smoke` e su POSIX `idiffctl` usa server simulati se Python è disponibile. I test video dipendono dalla build FFmpeg e dai file generati tramite il comando ffmpeg. Alcuni sorgenti dell’app vengono compilati direttamente nei test. `test_logging_integration.cpp` resta escluso per un problema di collegamento con `ImageLibrary::upload`. Il dominio dipende ancora da SDL2 per le texture.

La parte specifica del sistema è in [platform](src/app/platform/). Su macOS usa Objective-C++ e Homebrew, su Linux l’implementazione POSIX e su Windows MSVC con vcpkg. Il workflow di release prepara ZIP Windows e ZIP/DMG macOS dopo i test. Lo script [macos_bundle_deps.sh](scripts/macos_bundle_deps.sh) incorpora le librerie dinamiche.

### Convenzioni

Usa il namespace `idiff` e C++17 senza estensioni. Mantieni le guardie di inclusione, `std::unique_ptr<Impl>` e operazioni di spostamento `noexcept`. Per gli strumenti di sviluppo CMake richiede l’esportazione di `compile_commands.json` sui generatori compatibili.
