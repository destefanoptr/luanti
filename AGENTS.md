# Fork di Luanti

Questo è un fork di Luanti su cui voglio fare modifiche.
Non voglio sporcare il tree dei sorgenti originali con file risultato di compilazione.
Per questo motivo bisogna eseguire i comandi `cmake`, `make` e simili sempre
all'interno della sotto-directory `build` (quindi prima si fa `cd build` e poi si lancia
da lì).

Segui le regole qui sotto

# Non lanciare tu cmake

In generale sono io a lanciare i comandi cmake da dentro la directory `build`.
Se dovesse servirti lanciare `cmake` chiedi prima il permesso o spiegami cosa
lanciare.

Ogni esecuzione di `cmake` deve tassativamente definire `-DCMAKE_INSTALL_PREFIX=<root del progetto>/build/install`.

# Regole per la compilazione

La compilazione deve essere lanciata da dentro la directory `build`. Puoi farla anche tu
ma fai `cd build` e poi lancia `make` (con opzioni se ti serve).

# Installazione

L'installazione deve essere eseguita così:

```bash
cd build
make install
```

Installerà i risultati in `<root del progetto>/build/install`

# Esegui sempre i test dopo le modifiche

Ogni volta che modifichi il codice (file in `src/`, `lib/`, `builtin/` o in generale
sorgenti compilati), hai l'obbligo di:

1. ricompilare da `build` (`cd build && make -j$(nproc)`);
2. lanciare i test opportuni, come descritto nella sezione "Test automatici" qui
   sotto.

Compilare non è sufficiente: una modifica che compila ma rompe i test non è
conclusa. In particolare, dopo ogni modifica ai sorgenti:

- esegui `./bin/luanti --run-unittests` da `build` se il cambiamento è trasversale,
  oppure `./bin/luanti --test-module <modulo>` sui moduli che coprono l'area
  toccata (es. `TestMap` per `src/map.cpp`, `TestSettings` per `src/settings.cpp`);
- se la modifica tocca il server, la generazione mappa o i percorsi di errore,
  lancia anche gli script di integrazione pertinenti in `util/`;
- se hai toccato solo documentazione (`*.md`, `doc/`, `po/`, commenti), i test non
  sono necessari: dillo esplicitamente nel riepilogo.

Nel riepilogo finale indica sempre quali test hai eseguito e con quale esito. Non
presentare un lavoro come completato se i test falliscono: in quel caso correggi
la causa (mai indebolire, disabilitare o saltare i test per farli passare),
oppure spiega chiaramente cosa non hai potuto eseguire e perché.

# Test automatici

I test non usano CTest: non esistono `add_test`/`enable_testing`, quindi `ctest`,
`make test` e `BUILD_TESTING` non servono. I test sono eseguiti direttamente
dall'eseguibile compilato, che deve essere costruito con `-DBUILD_UNITTESTS=TRUE`
(è il default; controlla `BUILD_UNITTESTS` in `build/CMakeCache.txt`).

Ci sono due suite distinte, entrambe incluse nel binario: quella storica in
`src/unittest/` e quella basata su Catch2 in `src/test/`.

## Preparazione

Dopo aver modificato il codice, ricompila da `build`:

```bash
cd build
make -j$(nproc)
```

I binari finiscono in `build/bin/` (`luanti` e, se abilitato, `luantiserver`).
Quindi tutti i comandi di test vanno lanciati da dentro `build` (o indicando il
percorso `build/bin/luanti`).

## Unit test

```bash
cd build
./bin/luanti --run-unittests          # tutta la suite (interna + Catch2)
./bin/luanti --test-module TestSettings   # un solo modulo
./bin/luanti --run-tests              # solo i test Catch2 (accetta argomenti Catch2)
```

Il valore di ritorno è 0 se tutti i test passano, 1 altrimenti: è affidabile per
uso in script. In fondo all'output c'è il riepilogo "Unit Test Results".

I nomi dei moduli sono le classi in `src/unittest/test_*.cpp` senza il prefisso
`Test` (es. `TestSettings`, `TestMap`, `TestLua`). Con `--test-module` un nome
non trovato viene passato a Catch2 come nome di test/tag.

## Test di integrazione (script)

Oltre agli unit test ci sono script in `util/` che avviano davvero il gioco/server:

- `util/test_error_cases.sh` — verifica i percorsi di errore del server
- `util/test_singleplayer.sh` — sessione singleplayer con rendering software
- `util/test_multiplayer.sh` — server + client in locale
- `util/stress_mapgen.sh` — stress test della generazione mappa

Cercano l'eseguibile in `util/../bin/luanti`, quindi vanno lanciati **dalla root
del progetto**, non da `build`, dopo aver compilato:

```bash
./util/test_error_cases.sh
./util/test_singleplayer.sh
```

Creano da soli la directory temporanea `tests/` e richiedono `xvfb` per i test
grafici in ambienti senza display.

## Benchmark

Sono separati dai test (`BUILD_BENCHMARKS`, disabilitato di default): richiedono
una ri-configurazione con `-DBUILD_BENCHMARKS=1` (oltre a
`-DCMAKE_INSTALL_PREFIX=<root del progetto>/build/install`). Poi:

```bash
cd build
make -j$(nproc)
./bin/luanti --run-benchmarks
```
