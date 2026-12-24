# Room 99 — contrato entre la interfaz (ui/) y el motor (source/)

La app es C++ (JUCE 9 + Tracktion Engine) y muestra `ui/index.html` dentro de un WebView2.
La interfaz habla con el motor solo por este contrato. Nada más se comparte.

## Cómo se llama al motor desde JS

El motor inyecta `window.__JUCE__`. Protocolo (igual al de la librería oficial de JUCE):

```js
// llamar una función nativa: devuelve una Promise con el resultado
window.__JUCE__.backend.emitEvent("__juce__invoke", { name, params: [...args], resultId });
// el resultado llega en el evento "__juce__complete" con { promiseId: resultId, result }
window.__JUCE__.backend.addEventListener("__juce__complete", ({ promiseId, result }) => ...);
// eventos que manda el motor
window.__JUCE__.backend.addEventListener("tick", payload => ...);
```

`ui/bridge.js` envuelve esto en `call(name, ...args)` y `on(event, fn)`.
Si `window.__JUCE__` no existe (página abierta en un navegador normal), `bridge.js` usa
una simulación en memoria con el mismo contrato, para probar la interfaz sin el motor.

## Funciones nativas (JS → C++). Todas devuelven Promise.

| Nombre | Argumentos | Devuelve |
|---|---|---|
| `getState` | — | `State` |
| `transport` | `action`, `a?`, `b?`, `c?` | `Transport` |
| `setTrack` | `trackId`, `prop`, `value` | `Track`; con `"volume"` o `"pan"` solo `{ id, volume }` o `{ id, pan }`, porque al arrastrar llegan muchos por segundo (con `"arm"` el motor además manda `"state"`, porque armar una pista desarma las demás) |
| `addTrack` | `name` | `State` |
| `removeTrack` | `trackId` | `State` |
| `importOriginals` | — (abre el selector de archivos; lo que no sea WAV, AIFF, FLAC, Ogg o MP3 **por dentro** se convierte a WAV, `source/Decode.*`) | `State` |
| `getPeaks` | `clipId`, `points`, `from?`, `seconds?` | `number[]` (0..1, uno por punto); con `from` y `seconds`, solo ese pedazo del clip (para el zoom). `null` si el proyecto se cerró antes de terminar: hay que volver a pedirla |
| `setInput` | `inputName` | `State` |
| `getOutputs` | — (se pide al abrir el menú Output) | `{ outputs: string[], current: string }`, vacíos si no hay ninguna |
| `setOutput` | `outputName` | `State` |
| `setSingMode` | `bool` | `State` |
| `audioSettings` | — (abre la ventana nativa de audio) | `null` |
| `getPedals` | `trackId` | `Pedal[]` |
| `getAvailablePedals` | — | `PedalType[]` |
| `addPedal` | `trackId`, `type` | `Pedal[]` |
| `setPedalParam` | `trackId`, `pedalId`, `paramId`, `value` (0..1 normalizado) | `Pedal` |
| `setPedalEnabled` | `trackId`, `pedalId`, `bool` | `Pedal[]` |
| `removePedal` | `trackId`, `pedalId` | `Pedal[]` |
| `movePedal` | `trackId`, `pedalId`, `newIndex` | `Pedal[]` |
| `openPedalEditor` | `trackId`, `pedalId` (ventana del VST3) | `null` |
| `scanPlugins` | — (busca VST3 en las carpetas estándar; tarda) | `PedalType[]` |
| `exportWav` | — (pide dónde guardar y mezcla toda la canción a WAV) | `ExportResult`, `null` si se canceló, o `{ error }` con el motivo en español |
| `reloadUi` | — | `null` |

Acciones de `transport`:
- `"toggle"` play/stop · `"play"` · `"stop"`
- `"record"`: si graba, para; si no, empieza a grabar en la pista armada
- `"start"`: vuelve al inicio (o al inicio del bucle si el bucle está activo)
- `"seek"`, `a` = segundos
- `"loop"`, `a` = bool activo, `b`/`c` = inicio/fin en segundos (opcionales)

Propiedades de `setTrack`: `"volume"` (dB, −60..+6), `"pan"` (−1 izq .. 0 centro .. +1 der),
`"mute"` (bool), `"solo"` (bool), `"arm"` (bool; armar una pista desarma las demás y le asigna
la entrada actual), `"name"` (texto).

## Eventos (C++ → JS)

- `"tick"` (30 veces por segundo):
  `{ playing, recording, position, looping, loopStart, loopEnd, inputDb, outL, outR }`
  (los niveles en dB, −100 = silencio)
- `"state"`: un `State` completo, cuando cambia la estructura (terminó una grabación,
  cambió el dispositivo, etc.)
- `"toast"`: `{ message, kind }`, `kind` = `"info"` | `"error"`
- `"exportProgress"`: `{ progress }` de 0 a 1 mientras se exporta

## Tipos

```ts
State = {
  session: { name: string, folder: string },
  length: number,                 // segundos de la línea de tiempo (mínimo 60)
  transport: Transport,
  tracks: Track[],                // en orden de arriba a abajo
  inputs: string[],               // entradas en español, ej. "Entrada 1", "Entradas 1 + 2"; setInput acepta este nombre o el del dispositivo
  currentInput: string,
  singMode: boolean,
  device: { name, input, type, sampleRate, bufferSize, latencyMs }   // name = salida, input = micrófono o mixer
}
Transport = { playing, recording, position, looping, loopStart, loopEnd }
Track = {
  id: string, name: string,
  kind: "original" | "mine",      // original = pista importada de la canción; mine = tus grabaciones
  volume: number, pan: number, mute: boolean, solo: boolean, armed: boolean,
  clips: { id, name, start, length, offset, source, trimmed, muted }[]   // segundos
}
Pedal = {
  id: string, type: string, name: string, enabled: boolean,
  isExternal: boolean,            // true = VST3 (tiene ventana propia)
  params: { id: string, name: string, value: number /*0..1*/, text: string /*"−18 dB"*/ }[]
}
PedalType = { type: string, name: string, category: "interno" | "vst3" }
ExportResult = {
  file: string,                   // ruta completa del WAV
  seconds: number,                // duración
  lufs: number,                   // sonoridad integrada (ITU-R BS.1770 / EBU R128), ej. -14.2
  truePeak: number,               // pico real en dBTP, ej. -1.1
  samplePeak: number              // pico de muestra en dBFS
}
```

Tipos de pedal internos: `"eq"`, `"compressor"`, `"reverb"`, `"delay"`, `"chorus"`, `"phaser"`.
Los VST3 usan `"vst3:<identificador>"` tal como los devuelve `getAvailablePedals`.
`params` trae como máximo los 2 o 3 parámetros principales de cada pedal (los que van en perillas).

## Módulos

- Proyectos: `listProjects()`, `openProject(name)`, `newProject(name)` → estado o `{ error }`; `deleteProject(name)` → lista o `{ error }` (a la papelera; nunca el abierto); `renameProject(from, to)` → `{ list, state }` o `{ error }`; al cambiar de proyecto llega el evento `lyrics`.
- Asistente: ver docs/ASISTENTE.md. Afinador: docs/AFINADOR.md. Tonalidad: docs/TONALIDAD.md.
- Letra: `getLyrics()` → `{ text }`, `setLyrics(text)` → `null` (archivo `letra.cho` en la carpeta del proyecto). Ver docs/LETRA.md.

- Deshacer: `undo()`, `redo()` → estado (historial de Tracktion; Ctrl+Z, Ctrl+Y o Ctrl+Shift+Z).
- Mapa de la canción, en el estado: `song`: `null` (todavía sin analizar) o `{ bpm, start, beats, bars, sections: [{ type, bars }] }`. El compás `n` (desde 0) empieza en `start + n * beats * 60 / bpm` segundos de la línea de tiempo; `bpm` puede traer decimales y ya viene ajustado a "Tono y velocidad". `type`: intro, verso, precoro, coro, puente, final. Trae también `words` (las partes que marcaba la letra) y `mine` (si Uriel las corrigió: ya no se vuelven a detectar solas).
- `setSong(song)` → `State`: guarda el mapa con el proyecto (no entra en deshacer). Importar otra canción lo borra. `ui/song.js` lo pide solo cuando falta: `analyzeSong` mide tempo, energía, armonía (`chroma`) y voz por compás, y `ui/drumsong.js` busca los pedazos que se repiten. Se rehace al separar la canción o si cambian las partes de la letra. Prueba: `node tools/prueba-partes.mjs`.
- Las partes separadas (`stem`) aceptan `volume`, `pan` y `mute` con `setTrack`, y los conservan si se vuelve a separar.
- Regla en compases (`ui/grid.js`, solo interfaz): con `song`, la regla, las líneas de las pistas y el imán usan compases y tiempos; el botón «Regla: compases / segundos» lo cambia y se recuerda en `localStorage['room99.regla']`. Mayús al arrastrar suelta el imán.
- Metrónomo: `setMetronome({ mode: "off"|"rec"|"always", bpm, countIn: 0|1|2 })` → estado. En el estado: `metronome { mode, bpm, beats, countIn }`. La cuenta suena aunque el metrónomo esté apagado.
- Original: `setOriginal({ pitch: -6..6, speed: 0.5..1 })` → estado; se aplica a todas las pistas originales (Signalsmith Stretch). En el estado: `original { pitch, speed }`, leído de los clips.
- Tomas: cada clip trae `muted`. Una toma nueva silencia las que tapa en su pista (comparten más de 2 s, o la mitad de la más corta; si solo se rozan, suenan las dos); `selectTake(clipId)` → estado deja sonar esa y silencia las que se le enciman.
- Escoger lo mejor de cada toma: `chooseTake(clipId, start, end)` → estado, en segundos de la canción y en un solo paso de deshacer. De `start` a `end` suena la toma de ese clip (hasta donde tenga audio) y las demás callan; fuera de ahí nada cambia. Solo pistas `mine`. Las tomas se cortan en las orillas (imán de 50 ms a las uniones que ya haya) y cada una sigue completa, en pedazos que suenan o callan; los pedazos contiguos que quedan iguales se vuelven a juntar. En el clip, `take` (el nombre de su WAV) es el mismo en todos los pedazos de una toma.
- Con tomas en pedazos no hay margen para rozarse: nunca suenan dos a la vez. Al mover, recortar o borrar un pedazo, lo que deja libre lo sigue la toma de al lado y, si no hay, la más nueva (al recortar, solo la de al lado). Si el pedazo se cortó a mano con S y su vecino es de la misma toma, borrarlo deja el silencio. La lógica está en `source/Comp.cpp`; el cuadro, en `ui/takes.js`.
- Borrar una toma (tecla Supr): `removeClip(clipId)` → estado. Solo pistas `mine`; el WAV se queda en la carpeta y `undo()` la regresa. Si tapaba otras tomas, vuelve a sonar la más nueva.
- Mover una toma (arrastrar, o ← →): `moveClip(clipId, seconds, trackId?)` → estado. Con `trackId` (otra pista `mine` sin batería) la toma se pasa a esa pista y su lugar queda en silencio (no despierta la toma vieja de abajo, sonaría doble); un solo deshacer la regresa. `seconds` es cuánto se corre (negativo = antes). Solo pistas `mine`. Lo que quede antes de 0:00 se esconde (`offset`) y regresa al moverla a la derecha. Si tapa otra toma, la silencia; lo que deja libre vuelve a sonar, como al borrar.
- Recortar una toma (arrastrar una orilla): `trimClip(clipId, start, end)` → estado, en segundos de la canción. El audio no se mueve y el WAV no se toca: la orilla se puede jalar de vuelta hasta donde dura la grabación (`source` en el clip). `trimmed` son los segundos quitados a propósito del principio; mover la toma no los regresa.
- Cortar una toma (tecla S en la línea, o clic derecho): `splitClip(clipId, seconds)` → estado con un clip más. Los dos pedazos suenan igual que antes hasta que uno se mueve o se borra; toda orilla suelta lleva 5 ms de fundido para que no truene.
- Entrar o salir poco a poco (arrastrar el punto de la esquina de la toma, o clic derecho): `setFades(clipId, in, out)` → estado, en segundos. En el clip: `fadeIn`, `fadeOut` (0.005 = solo los 5 ms contra el clic). Sirve en tomas y en pistas originales; en la maqueta lo siguen todas sus partes. No en la batería. En tus pistas el fundido se aplica otra vez después de los pedales (`FadePlugin`, invisible, detrás del volumen): antes de una distorsión casi no se oye.
- Que protagonice (clic derecho en una toma tuya, o el Asistente en un solo): `setSpotlight(clipId, { mine, voice, guitars, band } | null)` → estado. Son dB (0 a −24) que se bajan tus otras pistas, la voz original, sus guitarras y lo demás **mientras suena esa toma** (entra 0.5 s antes, regresa en 1 s). En el clip: `spotlight`. Vive en la toma: se mueve, se corta y se deshace con ella. Lo aplica `FadePlugin` en cada pista; los faders no se mueven.
- Respaldos: copia de `sesion.tracktionedit` en `respaldos/` al abrir y cada 10 min (las últimas 20). `listBackups(project)` → `[{ file, modified }]`; `restoreBackup(project, file)` → `{ list, state }` o `{ error }`.
- Exportar: `exportWav("wav"|"mp3")`; MP3 a 320 kbps con el codificador de Windows (Media Foundation).
- Clip para redes: `exportClip({ start, end, title, subtitle, photo })` → como exportWav; MP4 vertical 1080×1920 a 30 fps (H.264 + AAC 192 kbps con Media Foundation), 3 a 90 s, entrada y salida de 0.5 s y −14 LUFS. `pickPhoto()` → `{ path, name }` o `null`.
- Máster: `setMaster({ on, preset: "natural"|"calido"|"brillante"|"pop"|"fuerte"|"suave", bass, mid, treble (dB ±6), glue (0..1), width (0..1.5), target (LUFS) })` → estado; en el estado `master { on, preset, bass, mid, treble, glue, width, target, gain, calibrated }`. Es un efecto propio (`room99master`, source/master) al final del máster: EQ, compresor de pegado, ancho estéreo, ganancia y limitador con anticipación a −1.2 dB de pico; va en la reproducción y en todas las exportaciones. Al encenderlo quita la cadena vieja del asistente, y al aplicar esa cadena el asistente lo apaga. `calibrateMaster(elegirPreajuste)` renderiza la canción (hasta 6 veces) para fijar la ganancia que llega al volumen final → estado + `result { lufs, before, passes, maxed }` o `{ error }`. El tick trae `master { lufs (3 s), peak, reduction }` mientras está encendido.
- **Limpiar voz:** `cleanVoice(clipId, {noise, echo, level, strength 0..2})` → estado + `{clip}` (toma nueva "… (limpia)" encima, la original silenciada) o `{error}`; `discardCleaned(clipLimpio, clipOriginal)` → estado. Ruido y eco con DeepFilterNet (`../herramientas/deepfilternet`), emparejar sin IA.
- **Afinar voz:** `tuneVoice(clipId, { tonic: -1..11 (0 = Do; -1 = todas las notas), minor, tuningCents, strength: 0..3 })` → estado + `{ clip, result: { step, before[], after[], centsBefore, centsAfter } }` (toma nueva "… (afinada)" encima) o `{error}`. `before` y `after` son la nota cantada (MIDI, 0 = sin tono) cada `step` segundos. Motor en `source/voice/PitchFix` (TD-PSOLA): mueve cada nota completa hacia la suya de la escala, así que quedan el vibrato, los deslices, el timbre y la duración; lo que no tiene tono sale idéntico. Con `strength: 3` (Robot) cada instante queda en la nota, sin vibrato ni deslices, como un Auto-Tune duro. En los demás, una nota fuera de la escala solo se respeta si se cantó clara (a menos de 20 cents). La interfaz (`ui/pitchfix.js`) manda la tonalidad ya transpuesta con `original.pitch`.
- Aplicar o cancelar (Limpiar y Afinar comparten cuadro): `keepTake(clip)` → estado; la toma nueva queda como un solo paso de deshacer. `discardCleaned(clip, clipOriginal)` → estado como antes de crearla, sin dejar pasos de deshacer.
- **Guardar:** `saveNow()` → `{ saved }` (ms) o `{ error }`: escribe el proyecto ya y deja copia en `respaldos/` (botón Guardar, Ctrl+S). El guardado automático sigue igual.
- **Orden de las pistas:** `moveTrack(trackId, beforeId)` → estado. `beforeId` vacío = hasta el final. La maqueta y sus partes no se mueven.
- **Mis cadenas:** `listChains()` → `[{ name, pedals }]`; `saveChain(trackId, name, overwrite)` → `{ list }`, `{ exists }` o `{ error }`; `loadChain(trackId, name)` → Pedal[] o `{ error }`; `deleteChain(name)` → lista (el archivo va a la Papelera). Un `.xml` por cadena en `cadenas/`, para todos los proyectos.
- **Cadenas listas:** `applyChain(trackId, "voz"|"acustica"|"bajo"|"bateria"|"piano"|"w2e:<guitarra>"|"nbt:<guitarra>", guitarra = strat|lespaul|tele)` → Pedal[] (reemplaza los pedales). Pedales internos nuevos: `amp` (Ampli 99: Tipo, Gain, Tono) y `gate` (Noise Gate: Umbral, Cierre). `nam` (Ampli NAM: Perfil, Entrada, Salida, Gabinete) toca un perfil `.nam` de la carpeta `perfiles/`; la perilla Perfil recorre los archivos por nombre y su texto dice el perfil cargado o por qué no cargó. La prueba de nivel es solo de la UI (usa `tick.inputDb`).
- **Doblador** (`doubler`, en `source/Fx`): dos copias de la pista, una a cada lado, tarde y con una deriva lenta de tiempo y tono distinta en cada una; los graves se quedan al centro y el volumen no cambia. Perillas: Voces, Apertura, Desfase (8 a 40 ms; la derecha va 1.35 veces más tarde) y Centro (en 0 quedan solo las dos copias).

- **Batería virtual** (fase 1): `addDrumTrack()` crea una pista con el sampler `room99drums` (DRS Kit) y un clip MIDI de compases enteros con un ritmo base. `getDrumBar(track, bar)` → `{ bar, bars, steps, brushes, cells: [[nota, paso, fuerza]] }` (pasos de semicorchea); `setDrumHit(track, bar, step, note, vel)` (vel 0 = quitar), `copyDrumBar(track, de, a)`, `setDrumBrushes(track, bool)`. Cada pista trae `drums: { brushes, hits: [seg, nota, fuerza, …] }` o `null`. El tick trae `kit` (avance de carga 0..1, −1 si falta el kit) cuando hay batería.
- **Baterista** (fase 2): el generador vive en `ui/drumgen.js` y es determinista (mismo plan, mismos golpes). El plan es JSON en la pista (`drums.plan`): `{ v:1, style, variant:'A'|'B'|'C', humanize, seed, sections:[{ type, bars, intensity, variant|null, fill, lock }], locks:[compás] }`. `setDrumPlan(track, json)` lo guarda; `writeDrumBars(track, totalBars, bars[], notas[beat, nota, fuerza, …])` ajusta el largo del clip y reemplaza solo esos compases en un paso de deshacer. Editar un compás a mano lo bloquea.
- **Baterista sigue la canción** (fase 3): `analyzeSong()` escucha las pistas originales (no silenciadas) y devuelve `{ bpm, start, beats, bars, energy[dB], drumEnergy[dB]|null, hits:[compás, paso, nota, fuerza, desfase, …] }` ya a la velocidad de "Tono y velocidad"; emite `drumProgress`. Una pista original cuyo nombre diga batería/drums/perc se toma como la batería aparte y se copia (bombo, tarola, hi-hat, crash). `ui/drumsong.js` arma las partes con la energía y, si la letra marca partes ([Verso], {soc}, "Coro:"…), con sus nombres. `writeDrumBars` acepta un 5.º argumento: dónde empieza el clip (segundos). Intensidad 0 = sin batería en esa parte. El plan guarda `bpm`, `start` y `orig` (la batería copiada por compás).
- **Maqueta separada con IA**: el State trae `maqueta` (id de la pista de la canción: la marcada con `room99Maqueta`, o la original más larga que no sea parte) y `separator` (si Demucs está instalado). `separateSong()` separa la maqueta con Demucs htdemucs_6s (sin internet; Python aparte en `herramientas/demucs`, script `tools/separar.py`; la app primero decodifica la canción a WAV) en 7 pistas originales con `stem` = voz, guitarra_ritmica, guitarra_lead, bajo, bateria, piano, otros (propiedad `room99Stem`), en `<proyecto>/separada/`. Cada parte sale por la pista de la maqueta (`setOutputToTrack`), así que su volumen, paneo, M y S mandan sobre todas; el clip propio de la maqueta queda silenciado. Prender o apagar una parte = `setTrack(id, 'mute', …)`. La rítmica y la lead se reparten por su lugar en el estéreo (centro → lead). Devuelve el State más `leadShare`. Emite `separateProgress {progress}`. `removeStems()` vuelve a la canción completa. Las dos son un solo paso de deshacer. La UI (`ui/maqueta.js`) mete las partes en `maqueta.stems` y las saca de la lista. `analyzeSong` escucha la parte de batería aunque esté apagada, nunca suma las partes a la mezcla y sí cuenta el clip silenciado de la maqueta.
