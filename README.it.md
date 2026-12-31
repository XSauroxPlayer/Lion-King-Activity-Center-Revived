# Lion King Activity Center Revived

*[Read in English](README.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

![La mappa delle Terre del Branco](docs/screenshot.png)

**Bottega dei giochi: Il Re Leone** (Disney Interactive, 1996), versione italiana di *Disney's Activity Center: The Lion
King*, su Windows 10 e 11. È un programma a 16 bit per Windows 3.1: Windows a 64 bit non può nemmeno avviarlo. Questo
progetto fa girare il `LKAC.EXE` originale, non modificato, in [otvdm (winevdm)](https://github.com/otya128/winevdm) e
aggiunge una propria `winmm.dll` che mostra l'immagine 640x480 del gioco ingrandita sul monitor e ne riproduce i filmati.
Tutto parte da una cartella: niente installazione, niente CD, niente registro.

## Giocare

1. Scarica `Lion-King-Activity-Center-Revived.zip` dalla pagina [Releases](../../releases) ed estrailo in una cartella
   dove puoi scrivere (non in Programmi).
2. Avvia `LionKingActivityCenter\LionKingActivityCenter.exe`.

Non serve installare nulla, montare immagini o avere il CD. Si gioca con il mouse; Alt+Invio passa da schermo intero a
finestra. Nel labirinto, con i gessetti e con il pennello magico, un clic comincia e un altro finisce. Giocatori, disegni
e partite restano nella cartella `LKAC`.

## Che cosa sistema

- **Programma a 16 bit.** Windows 10 e 11 (64 bit) non hanno il sottosistema a 16 bit. otvdm fa girare il gioco dalla
  propria cartella (`otvdm\`), senza installarsi; anche la sua cartella Windows (`otvdm\WINDOWS`) sta dentro il gioco.
- **Grafica.** Il gioco disegna 640x480 al centro di una finestra grande come lo schermo: oggi, un'immagine piccola in
  mezzo al nero. Ora l'immagine è ingrandita su tutto il monitor (o sulla finestra) dalla scheda video, sempre in 4:3, con
  pixel netti e bordi morbidi (`Filter=sharp`), sfumata o a pixel duri. Il mouse è convertito di conseguenza e i cursori
  del gioco crescono con l'immagine.
- **Filmati.** Molte animazioni usano il codec ARBC di Gryphon, un driver a 16 bit che nessun Windows di oggi può
  caricare. Il progetto ha un suo decodificatore, trasparenze comprese, dato solo al gioco: in Windows non si registra
  nulla.
- **Clic sulle figure in movimento.** Il gioco cerca la figura sotto il mouse in immagini da 1 a 24 bit per pixel; con i
  32 bit di oggi la risposta era sempre "nessuna" e nel labirinto non si poteva prendere Simba.
- **L'anno sull'attestato.** Era 1900 più le ultime due cifre: 1926 al posto di 2026.
- **Il mouse nel labirinto.** Il gioco lo tiene dentro il labirinto mentre Simba lo segue; ora viene liberato quando passi
  a un altro programma.
- **Spostare la cartella.** Il gioco scrive percorsi completi nell'elenco dei giocatori e in ogni disegno salvato. Se la
  cartella viene spostata o rinominata sono corretti all'avvio successivo, e non si perde nulla.
- **Caratteri e una voce mancante.** I due caratteri del gioco sono caricati solo per il gioco. Una voce ("vuoi salvare il
  tuo lavoro?") ha l'estensione sbagliata sul disco e ora si sente di nuovo.

## Impostazioni

`LionKingActivityCenter.ini`, nella cartella del gioco:

| Sezione | Chiave | Valori (predefinito per primo) | Effetto |
| --- | --- | --- | --- |
| `[Display]` | `Fullscreen` | `1`, `0` | schermo intero o finestra all'avvio (Alt+Invio cambia) |
| `[Display]` | `WindowScale` | `0`, `1`..`n` | finestra: 640x480 per n, 0 = la più grande che entra |
| `[Display]` | `Filter` | `sharp`, `smooth`, `nearest` | ingrandimento dell'immagine |
| `[Display]` | `IntegerScale` | `0`, `1` | solo multipli interi (bordi neri) |
| `[Display]` | `ScaleCursor` | `1`, `0` | ingrandisce i cursori del gioco |
| `[Display]` | `Renderer` | `gpu`, `gdi` | Direct3D 11, o GDI se la scheda video dà problemi |
| `[Debug]` | `LogLevel` | `1`, `0`, `2`, `3` | `LionKingActivityCenter_log.txt` accanto al gioco: 0 no, 1 essenziale, 2-3 debug |

## Compilare

Servono Python 3, 7-Zip e Visual Studio 2022 con gli strumenti C++, più la propria copia del disco italiano come immagine
in `iso\re leone.img` (o il suo percorso con `--image`; vanno bene anche .bin e .iso).

```
build.bat                                   :: wrapper\build\Release: winmm.dll, LionKingActivityCenter.exe, deskrun.exe
python tools\build.py                       :: game\ dall'immagine del disco (scarica otvdm v0.9.0 una volta)
powershell -File tools\make_dist.ps1        :: dist\LionKingActivityCenter\ e lo zip
```

`tools/build.py` legge direttamente l'immagine (ISO 9660), aggiunge otvdm (senza i file del suo installatore), il runtime
Visual C++ che gli serve, la nostra DLL e l'avvio (con l'icona del disco) e controlla che non manchi nulla.

## Prove

`tools/run_test.ps1` fa girare una copia del gioco in `work\` su un desktop nascosto (`tools/deskrun.c`), a bassa
integrità e con una scheda audio muta: non si vede e non si sente nulla, il mouse vero non viene toccato, e la prova viene
chiusa se il gioco apre la scheda audio vera. Salva le immagini in `shots\` e alla fine controlla con
`tools/check_clean.py` che nel registro e nelle cartelle dell'utente non sia cambiato nulla. `tools/arbc_check.py`
confronta il decodificatore ARBC con quello di ffmpeg.

Come funzionano il gioco e il port, e l'analisi che c'è dietro: [NOTES.md](NOTES.md) (in inglese).

## Licenza

Il codice del progetto è sotto licenza MIT ([LICENSE](LICENSE)). otvdm (winevdm) è GPL-2.0, con i sorgenti in
<https://github.com/otya128/winevdm>. Bottega dei giochi: Il Re Leone e i suoi dati appartengono ai rispettivi titolari
dei diritti; questo repository non ne contiene.

## Supporto

Se il progetto ti è utile, puoi [offrirmi un caffè su Ko-fi](https://ko-fi.com/xsauroxplayer).
