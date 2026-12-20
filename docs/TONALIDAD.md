# Detector de tonalidad

Dice en qué tono está la canción ("La menor · Am"), sus acordes, la relativa, un capo sugerido
y si cambia de tono. Escucha las pistas **original**; nunca toca el Edit desde otro hilo.

Archivos: `source/keydetect/KeyDetector.h/.cpp` (fuera del glob de CMake), `ui/key.js`, `ui/key.css`.
Captura con la simulación: `docs/capturas/tonalidad-mock.png`.

## Cómo funciona

1. Mezcla a mono los clips (respeta offset, largo y posición; filtro anti-alias de 8.º orden y remuestreo a 11 025 Hz).
2. FFT de 8192 (salto 0.19 s, Hann). Picos entre 50 Hz y 3.5 kHz, pesados por cuánto sobresalen del espectro
   vecino (blanqueo, ±1/3 de octava) y por (amplitud/máximo)^0.5.
3. Afinación: media circular de la desviación de los picos respecto a la rejilla de A440 (sirve con 432/435/445 Hz).
4. Croma de 12 clases con suma sub-armónica (f/2, f/3, f/4 con peso 0.6ⁿ) y correlación con los perfiles de
   Krumhansl-Kessler para las 24 tonalidades. Confianza = probabilidad (softmax) × claridad × variedad de notas.
5. Cambios de tono: ventanas de 20 s (salto 10 s), Viterbi con penalización por cambio, frontera afinada cuadro
   a cuadro, secciones de menos de 25 s se funden. Si hay cambio, la tonalidad principal es la que más dura.

## Contrato (añadir a CONTRATO.md)

| Nombre | Argumentos | Devuelve |
|---|---|---|
| `detectKey` | `trackIds?` (array; sin él = todas las pistas `original`, y si no hay, todas) | `KeyResult`, `{ error }` (español) o `{ cancelled: true }` |

Evento: `"keyProgress"`: `{ progress }` de 0 a 1 (unas 10 veces por segundo como máximo).
Llamar `detectKey` mientras otra corre cancela la anterior (esa promesa recibe `{ cancelled: true }`).

```ts
KeyResult = {
  key: "La menor", tonic: "La", mode: "mayor" | "menor", english: "Am",
  pitchClass: 9, minor: true,             // 0 = Do
  confidence: 0.82,                       // 0..1
  relative: "Do mayor", relativeEnglish: "C",
  alternatives: { key, english, score }[],  // las 3 siguientes, score 0..1
  tuningHz: 440.0, tuningCents: 0,        // 440 si está a menos de 3 cents
  chords:   ["Am","Bdim","C","Dm","Em","F","G","E"],     // tríadas diatónicas en orden de grado
  chordsEs: ["Lam","Si°","Do","Rem","Mim","Fa","Sol","Mi"],
  degrees:  ["i","ii°","III","iv","v","VI","VII","V"],   // en menor se añade el V mayor (menor armónica)
  capo: null | { fret: 1, shape: "Am", shapeEs: "Lam" }, // guitarra: capo + figuras abiertas
  sections: { start, end, key, english, confidence }[],  // vacío si no cambia de tono; segundos de la línea de tiempo
  seconds: 214.0, clips: 4
}
```
Los nombres usan `#` y `b` ASCII (`"Sib menor"`, `"F#"`); `key.js` los muestra como ♯/♭.

## Integración

**CMakeLists.txt**: el glob es `source/*.cpp`; añadir
`target_sources(Room99 PRIVATE source/keydetect/KeyDetector.cpp source/keydetect/KeyDetector.h)`.

**Session.h**
```cpp
#include "keydetect/KeyDetector.h"
// public:
void detectKey (const juce::var& trackIds, std::function<void (juce::var)> done);
// private (después de peakPool, para que se destruya antes que el Edit):
room99::keydetect::KeyDetector keyDetector;
```

**Session.cpp** (en `~Session()`, antes de `edit = nullptr`, nada extra: el destructor del detector cancela y espera; no llama `done`).
```cpp
void Session::detectKey (const juce::var& trackIds, std::function<void (juce::var)> done)
{
    juce::StringArray wanted;
    if (auto* ids = trackIds.getArray())
        for (auto& id : *ids) wanted.add (id.toString());

    auto collect = [&] (bool originalsOnly)
    {
        std::vector<room99::keydetect::ClipSource> out;
        for (auto t : te::getAudioTracks (*edit))
        {
            const bool pick = ! wanted.isEmpty() ? wanted.contains (t->itemID.toString())
                            : ! originalsOnly || t->state.getProperty (kindProperty).toString() == kindOriginal;
            if (! pick) continue;
            for (auto c : t->getClips())
                if (auto w = dynamic_cast<te::WaveAudioClip*> (c))
                {
                    auto pos = w->getPosition();
                    out.push_back ({ w->getOriginalFile(), pos.getOffset().inSeconds(), pos.getLength().inSeconds(),
                                     pos.getStart().inSeconds(), 1.0f });
                }
        }
        return out;
    };

    auto sources = collect (true);
    if (sources.empty() && wanted.isEmpty())
        sources = collect (false);

    keyDetector.analyse (std::move (sources), std::move (done), [this] (double p)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("progress", p);
        emit ("keyProgress", juce::var (o));
    });
}
```
(Ganancia 1: el volumen/mute de la pista es para escuchar, no para la tonalidad.)

**MainComponent.cpp** (`createBrowserOptions`):
```cpp
.withNativeFunction ("detectKey", [&s] (const Args& a, Completion done) { s.detectKey (argAt (a, 0), std::move (done)); })
```

**index.html**: `<link rel="stylesheet" href="key.css">` después de `styles.css`. Usa el botón
`#toolKey` ("Tono") de las herramientas de arriba: muestra el tono detectado y abre la consola, donde también
está "Tono y velocidad de la maqueta".

**app.js**
```js
import * as KEY from './key.js';
import * as LYRICS from './lyrics.js';               // si el panel de letra está
// en applyState(st), después de renderTop():
KEY.sync(st);
// una vez al arrancar: los acordes de la tonalidad como sugerencias del panel de letra
KEY.onResult((r) => LYRICS.setSuggestedChords(r.chords, r.english));
```
`key.js` guarda el último resultado por sesión en `localStorage` (con una firma de los clips originales) y
marca el chip con un punto ocre si las pistas cambiaron desde entonces. Sin `window.__JUCE__` simula un
resultado (con progreso y un cambio de tono) para probar la interfaz.

## Pruebas (programa aparte, no está en el repo)

19/19 con audio sintético (acordes con armónicos, bajo y arpegio) pasando por archivos WAV, como en la app:
Do mayor, La menor, Mi menor (V7), Fa# mayor (I-vi-IV-V), Sib menor, Sol a 435 Hz (sale 434.9), Re a 432 Hz
a 48 kHz (431.9), Mib a 445 Hz (444.9), modulación Do→Re a los 60 s (frontera 59.9 s), subida Sol→La en los
últimos 32 s (frontera 88.0 s), Re mayor pop con batería, clips con offset de 12 s y 2 pistas a 44.1/48 kHz,
batería sola (confianza 0.22 y 0.09), archivo inexistente (error), 4 pistas × 4 min (1.6 s), y la API
asíncrona: progreso en el hilo de mensajes, cancelar al volver a llamar, destruir a media análisis (no llama
`done`, espera 5 ms). `Am F C G` (i-VI-III-VII) sale Do mayor: es la ambigüedad normal de las relativas.

## Límites

- Clips con cambio de velocidad/tono, bucles o fades de Tracktion se leen como audio plano.
- Analiza como mucho 20 min de línea de tiempo. MP3 largos tardan más en leerse (el progreso lo muestra).
- Relativas (La menor / Do mayor) y quintas se confunden cuando la canción no insiste en su tónica; por eso
  se muestran las alternativas. Probado solo con audio sintético.
