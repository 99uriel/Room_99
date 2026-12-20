# Afinador (tuner)

Archivos: `source/tuner/Tuner.h/.cpp`, `ui/tuner.js`, `ui/tuner.css`. Captura: `docs/capturas/afinador-mock.png`.

## Diseño

- **Audio**: con el afinador encendido, `room99::Tuner` se agrega como un `juce::AudioIODeviceCallback` más en
  `engine.getDeviceManager().deviceManager` (no depende del Edit, de armar pistas ni del contexto de reproducción).
  Copia el canal de la entrada elegida (mismo mapeo que Tracktion: `WaveInputDevice::getChannels()[i].indexInDevice`)
  a un `juce::AbstractFifo` sin locks ni memoria nueva; su salida es silencio (JUCE suma las salidas).
- **Análisis** (hilo "Room99 afinador", ~30 Hz): pasa-altos 40 Hz, pasa-bajos 5 kHz, diezmado a ~44-48 kHz,
  compuerta RMS (abre −52 dBFS, cierra −58), YIN (60-1500 Hz, umbral 0.15) con interpolación parabólica y
  refinamiento en el múltiplo más largo del periodo, mediana de 5 lecturas, suavizado, histéresis de nota (55 cents),
  `inTune` entra con |cents| < 3 y sale con ≥ 4, mantiene la nota ~330 ms al callar. Costo: 0.2 ms (440 Hz) a 1.2 ms (73 Hz) por lectura.
- Apagado no cuesta nada (sin callback ni hilo).

## Contrato (agregar a CONTRATO.md)

| Nombre | Argumentos | Devuelve |
|---|---|---|
| `setTuner` | `bool` (encender/apagar) | `TunerReading` |
| `setTunerReference` | `hz` (La4, 430..450, por defecto 440) | `TunerReading` |

Evento `"tuner"`: `TunerReading`, 30 veces por segundo mientras está encendido.

```ts
TunerReading = {
  active: boolean,      // hay nota sonando (si es false, note/octave/hz son la última nota, para mostrarla apagada)
  note: string,         // "Do" "Do#" "Re" "Re#" "Mi" "Fa" "Fa#" "Sol" "Sol#" "La" "La#" "Si", "" si nunca hubo
  octave: number,       // 4 en La4
  noteName: string,     // "A4"
  cents: number,        // −50..+50 (hasta ±55 junto a la histéresis), 1 decimal
  hz: number,           // frecuencia medida, 1 decimal
  inTune: boolean,      // |cents| < 3 (se queda hasta |cents| ≥ 4)
  reference: number     // La de referencia en Hz
}
```

## Integración

1. `CMakeLists.txt`: `file(GLOB ROOM99_SOURCES CONFIGURE_DEPENDS source/*.cpp source/*.h source/tuner/*.cpp source/tuner/*.h)`
2. `Session.h`: `#include "tuner/Tuner.h"`; miembro **después** de `te::Engine engine;`:
   `room99::Tuner tuner { engine };` y público `room99::Tuner& getTuner() noexcept { return tuner; }`
3. `Session::timerCallback()`, después de `emit ("tick", tick);`:
   ```cpp
   if (tuner.isEnabled())
   {
       tuner.setInput (currentInput);   // barato; también sigue cambios de dispositivo
       emit ("tuner", tuner.getReading());
   }
   ```
4. `MainComponent.cpp`, en `createBrowserOptions()`:
   ```cpp
   .withNativeFunction ("setTuner", [&s] (const Args& a, Completion done)
   {
       s.getTuner().setEnabled ((bool) argAt (a, 0));
       done (s.getTuner().getReading());
   })
   .withNativeFunction ("setTunerReference", [&s] (const Args& a, Completion done)
   {
       s.getTuner().setReferenceHz ((double) argAt (a, 0));
       done (s.getTuner().getReading());
   })
   ```
5. `index.html`: `<link rel="stylesheet" href="tuner.css">` y `<div id="tunerSlot"></div>` entre las
   herramientas de arriba (Baterista, Afinador, Tono). Ahí pone su botón y la pantalla que se despliega debajo.
6. `app.js`: `import './tuner.js';` (la tecla T abre/cierra; `?afinador` lo abre al cargar).

Sin motor, tuner.js simula una guitarra que se va afinando (no toca mock.js).

## Límites

- Una entrada a la vez (la actual); si es estéreo, promedia los dos canales.
- Por debajo de 65 Hz con mucho ruido (SNR 20 dB, seno puro) el error puede pasar de 1 cent.
- Inarmonía de cuerdas (piano grave) da la altura "promedio" del periodo, como casi todos los afinadores.
