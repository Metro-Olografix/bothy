# Bothy · Icone pixel art per T-Deck Pro

Set per Bothy v4.7, progetto Abruzzo Off-Grid di Metro Olografix. Il firmware disegna a 1 bit sullo schermo da 240 × 320 pixel. I bordi seguono la griglia. Le ombre più ampie usano un retino ordinato con matrice 4 × 4, fissato alle coordinate dell'icona. Ogni ridisegno restituisce gli stessi punti. Per i simboli più piccoli ho privilegiato sagome piene e spazi bianchi.

## Prova sul T-Deck con il firmware attuale

1. Copia la cartella `microSD/Icone` alla radice della scheda, conservando i file da `01.pbm` a `06.pbm`. Il primo percorso sarà `/Icone/01.pbm`.
2. Con la scheda montata, apri **Ufficio → Biblioteca → Icone** e scegli un file.
3. Le prime cinque tavole mostrano sei icone ciascuna. La sesta raccoglie comandi, stati e simboli extra. Controlla in particolare le onde LoRa, le cuffie e il retino della cartella File.

Questa prova visualizza le tavole senza modificare il menu. Per sostituire le icone serve ricompilare Bothy.

## Contenuto

| Cartella in Bitmap | Numero | Dimensione | Uso nella patch completa |
|---|---:|---|---|
| app_48 | 30 | 48 × 48 | 20 app e 4 gruppi nel menu, 3 app LoRa e 3 giochi nei sottomenu |
| quick_32 | 15 | 32 × 32 | 7 coppie acceso/spento e LTE non disponibile |
| status_16 | 17 | 16 × 16 | 7 coppie di stati e 3 livelli LTE intermedi |
| extra_16 | 22 | 16 × 16 | Riserva per batteria, audio, chiamate, blocco e altri controlli |

La patch usa 62 glifi. I 22 extra restano disponibili come file e array separati. Testi, batteria e simboli interni dei caratteri originali rimangono invariati. Le icone seguono le voci presenti nei sorgenti, comprese quelle soggette a configurazione. La voce SSH della v4.7 conserva il suo avviso di indisponibilità.

- **Tavole** raccoglie i fogli di confronto, le viste 1× e in negativo e il riepilogo delle schermate.
- **Simulatore** contiene otto schermate LVGL da 240 × 320 pixel in italiano. Le indicazioni di rete, l'ora e la batteria provengono dal simulatore.
- **Bitmap** contiene i PNG e i PBM P4 monocromatici. L'indice CSV associa ogni disegno alla funzione e al codice del glifo. Le due serie di stato e comandi condividono alcuni codici in font diversi.
- **Studio** conserva la prima proposta grafica generata con il riferimento a colori. Per l'uso sul dispositivo fanno fede le bitmap native.
- **Firmware** contiene la patch, la versione dei file da copiare, le licenze e i test.
- **Sorgenti** contiene i disegni programmati e gli esportatori Node.js.

## Integrazione

Parti dai sorgenti di Bothy v4.7. Conserva le tue eventuali modifiche locali. Per la versione completa copia `Firmware/Bothy-v4.7-icone.patch` nella radice del progetto ed esegui da lì

```sh
git apply --check Bothy-v4.7-icone.patch
git apply Bothy-v4.7-icone.patch
```

In alternativa puoi copiare il contenuto di `Firmware/overlay` nella radice della v4.7 mantenendo le sottocartelle. Le due procedure producono gli stessi otto file. Il sorgente C è già generato. Compila il progetto con il consueto profilo T-Deck Pro. Il pacchetto contiene solo risorse e codice sorgente, senza un'immagine flash.

Per scegliere le singole modifiche usa **al posto della patch completa** i file in `Firmware/Parti`.

| File | Effetto |
|---|---|
| 01-font.patch | Sostituisce le icone esistenti e aggiunge al font sei glifi riservati ai sottomenu. |
| 02-sottomenu.patch | Con il nuovo font mostra le icone accanto a LXMF diretto, Chat RRC, Nodo LXMF, Trail, Rebound e Stack. |
| 03-etichette.patch | Aumenta l'altezza delle sole voci nelle cartelle quando serve spazio per il testo. Evita la sovrapposizione con ProgCleanCo grande. |

Le dimensioni e le posizioni della pagina principale rimangono quelle originali. Se applichi solo il primo file rimangono le righe testuali nei sottomenu e il problema di spazio con ProgCleanCo grande.

## Modifica e verifiche

I disegni da 48 pixel sono in `Sorgenti/apps.js`. Le altre dimensioni e gli extra sono in `Sorgenti/micro.js`. Dalla radice del pacchetto questi comandi rigenerano i file in una nuova cartella con Node.js, senza pacchetti esterni.

```sh
node Sorgenti/assets.js Risultato/Bitmap
node Sorgenti/native.js Risultato/pixel-ink.json
```

Per aggiornare il font, sostituisci `src/ui/assets/pixel-ink.json` nel progetto già modificato e lancia `python3 scripts/generate-ink-fonts.py` dalla radice di Bothy con Pillow installato. Il file `Bitmap/bothy_pixel_ink.h` è un'opzione autonoma per altri programmi C e C++. Il bit più significativo è a sinistra, 1 indica inchiostro e ogni riga comincia su un byte. LVGL usa invece la propria codifica compatta nel font generato.

`python3 Firmware/verify.py` confronta il C allegato e le matrici originali. Accetta anche la radice di un progetto modificato come argomento. Per ripetere i test sul simulatore, con GNU Make, GCC, G++, Bash, Python 3 e LVGL 8.3.11 locale, indica tre percorsi, l'ultimo destinato a una nuova cartella di risultati.

```sh
bash Firmware/repeat/check.sh /percorso/bothy-modificato /percorso/lvgl-8.3.11 /percorso/risultati
```

Vedi `Firmware/verifica.txt` per l'esito. La prova fisica del contrasto e dell'immagine residua dopo un aggiornamento parziale resta da fare sul pannello.
