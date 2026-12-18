# Room 99 — Letra y acordes

Panel que se despliega desde la derecha **encima de la zona de pistas** (`.arr`), con la letra de la
canción y los acordes justo encima de la sílaba donde cambian. Archivos: `ui/lyrics.js`, `ui/lyrics.css`.

## Por qué ahí

- Ocupa solo la zona de pistas: el transporte, el medidor de entrada y la pedalera siguen a la vista
  mientras cantas o grabas. Las pistas quedan a la izquierda (se ven y se pueden tocar).
- Encima, sin empujar la línea de tiempo: no hay que tocar `timeline.js` ni re-medir nada.
- Ancho ajustable arrastrando el borde izquierdo (320 px hasta el ancho de la zona − 160 px;
  doble clic = 460 px). Abierto/cerrado, ancho, tamaño de letra, Do/Re/Mi, Auto y velocidad
  se recuerdan en `localStorage` (`room99.letra.ui`).

## Cómo se usa

- **Ver** (al abrir): letra grande (Franklin Gothic Book, crema sobre Night), acordes en Rockwell bold ocre.
  Cada palabra no se parte; los acordes van en piezas *acorde arriba / sílaba abajo*, así que al angostar
  el panel la línea se parte entre palabras y el acorde no se mueve de su sílaba (sangría colgante en la
  continuación). Herramientas: `A− A+` (16–48 px), `−1 [tono] +1`, `CAPO − n +`, `Do Re Mi`, `Auto − v +`.
- **Transportar**: `−1/+1` solo cambia la vista y aparece una barra "Vista +2: Am → Bm · Guardar en la
  letra · Volver". Solo **Guardar** reescribe el texto (y el `{key:}` si existe). Así probar tonos no
  ensucia la letra. Los # o b se eligen por la tonalidad destino (Bbm usa Gb y Db; D usa F#, Bb prestado
  sigue Bb). Tonalidad = `{key:}` de la letra, si no la del detector, si no se adivina por los acordes.
- **Capo**: se guarda en la letra como `{capo: n}`. En Ver los acordes se muestran como posiciones para
  tocar con cejilla y abajo dice "Capo 3: tocas como F#m y suena en Am".
- **Do Re Mi**: solo cambia cómo se ven (Am → Lam, F#m7/C# → Fa#m7/Do#). El texto se queda igual.
- **Auto**: desplaza la letra sola **solo mientras la canción suena** (evento `tick` → `playing`) y en Ver.
  Si mueves la letra con la rueda, sigue desde ahí.
- **Editar · Sobre la letra**: toca una letra → ventanita con la paleta (acordes de la tonalidad + los que
  ya usa la canción + casilla "Otro"); toca un acorde → cambiarlo o "Quitar acorde"; arrastra un acorde
  a otra letra (también a otra línea). Una marca ocre muestra dónde caerá. `Deshacer` / Ctrl+Z.
- **Editar · Texto**: el ChordPro tal cual, con la paleta abajo (inserta `[X]` donde está el cursor,
  Ctrl+Z lo deshace). **Pegar con Ctrl+V** un bloque de "acordes arriba de la letra" (como en las páginas
  de acordes) lo convierte solo a ChordPro. El botón "Pegar de internet" hace lo mismo leyendo el
  portapapeles (si WebView2 no da permiso, avisa que uses Ctrl+V).

## Formato guardado (ChordPro)

```
{title: Cuarto 99}
{artist: Canción de prueba}
{key: Am}
{capo: 2}            ← opcional
[Verso 1]            ← encabezado: [Texto] que no es acorde, o líneas "Coro:", "Verso 2", "Intro"…
[Am]Dejo la ventana a[F]bierta por la noche
{soc: Coro} … {eoc}  ← coro con barra a la izquierda ({sov}/{sob} también)
{c: Repite el coro}  ← comentario
[Am]   [F]   [E7]   [Am]   (x2)   ← línea solo de acordes
```

Conversión al pegar (probado): acorde después del final de la línea → `amor [G]`; línea de acordes sin
letra debajo (intro, antes de un encabezado o línea vacía) → `[Am]  [F]  [C]  [G]`; `Intro: Am F C G` →
`[Intro]` + acordes; acordes con bajo (`G/B`), dos acordes en una palabra (`[C]Amo[G/B]r`), tabuladores,
`(x2)` y `|` aceptados; un acorde que cae en el espacio justo antes de una palabra se pega a la palabra.
Una línea es "de acordes" solo si **todas** sus palabras son acordes (A–G o Do–Si, #/b, m, maj7, 7,
sus2/4, dim, aug, add9, 6/9, /bajo, N.C.) o relleno (`|`, `x2`, `-`).

## API (ui/lyrics.js)

```js
import { initLyrics, openLyrics, setSuggestedChords, reloadLyrics } from './lyrics.js';
initLyrics({ host, button, shortcut })   // una vez; devuelve { open, setSuggestedChords, reload, flush }
//   host:     dónde se despliega (por defecto document.querySelector('.arr'))
//   button:   botón que abre/cierra; si no se pasa, crea "Letra" (.chip.lyr-tbtn) al inicio de .top .r;
//             pasa null para no tener botón
//   shortcut: tecla, por defecto "t" (no actúa si escribes en un input/textarea, ni con Ctrl/Alt)
openLyrics(true | false | undefined)     // abrir / cerrar / alternar
setSuggestedChords(['Am','Dm','Em','F','G','C'], 'Am')   // para ui/key.js; null = volver a la paleta propia
reloadLyrics()                           // volver a pedir la letra al motor
```

`setSuggestedChords(chords, englishKey)` cambia la paleta (ventanita y barra de Texto) y, con la
tonalidad, cómo se escriben los # y b al transportar. Si la letra tiene `{key:}`, esa manda.

Funciones puras exportadas (para pruebas): `toChordPro`, `hasChordLines`, `transposeSong`,
`transposeChord`, `toSpanish`, `parseSong`, `guessKey`, `parseKey`, `keyName`, `isChord`, `SAMPLE`.

## Integración (para el coordinador)

1. `index.html`, en `<head>` después de `styles.css`:
   `<link rel="stylesheet" href="lyrics.css">`
2. Botón: lo más simple es dejar que `initLyrics()` lo cree (queda primero en `.top .r`:
   `[Letra] [Entrada] [Latencia] [Asistente] [Exportar WAV]`). Si prefieres ponerlo a mano:
   `<button class="chip lyr-tbtn" id="btnLyrics" title="Letra y acordes (T)">Letra</button>` y pasarlo
   como `initLyrics({ button: document.getElementById('btnLyrics') })`.
3. `app.js`: `import * as LYRICS from './lyrics.js';` y, después de armar la interfaz, `LYRICS.initLyrics();`
   (z-index 8 dentro de `.arr`: queda bajo los menús 50, avisos 60 y el Home 90).
4. La tecla `T` no choca con las de app.js (Espacio, R, L, Inicio/Enter, Esc).

## Contrato: agregar a docs/CONTRATO.md

| Nombre | Argumentos | Devuelve |
|---|---|---|
| `getLyrics` | — | `{ text }` — contenido de `letra.cho` de la sesión (UTF-8), `""` si no existe |
| `setLyrics` | `text` (string ChordPro) | `null` — escribe `letra.cho` en la carpeta de la sesión |

Evento opcional C++ → JS: `"lyrics"` `{ text }` cuando el motor abre otra sesión (el panel descarta el
guardado pendiente y muestra la nueva letra). Si no se manda, se puede llamar `reloadLyrics()`.

La interfaz guarda 1 s después del último cambio, al cerrar el panel y al recargar la página.
Si `getLyrics` falla o no contesta en 2.5 s (motor viejo, o la simulación de mock.js), la letra se guarda
en `localStorage` (`room99.letra.texto`); en la simulación empieza con una canción de ejemplo original.

### Lado C++ (MainComponent.cpp, junto a las demás `withNativeFunction`)

```cpp
.withNativeFunction ("getLyrics", [&s] (const Args&, Completion done)
{
    auto f = s.getSessionFolder().getChildFile ("letra.cho");
    auto* o = new juce::DynamicObject();
    o->setProperty ("text", f.existsAsFile() ? f.loadFileAsString() : juce::String());
    done (juce::var (o));
})
.withNativeFunction ("setLyrics", [&s] (const Args& a, Completion done)
{
    s.getSessionFolder().getChildFile ("letra.cho")
        .replaceWithText (argAt (a, 0).toString(), false, false, "\n");   // escribe a un temporal y reemplaza
    done (juce::var());
})
```

`Session` necesita un getter `const juce::File& getSessionFolder() const { return sessionFolder; }`.

## Límites (v1)

- La letra no va sincronizada con el tiempo de la canción (Auto es velocidad fija mientras suena).
- Al soltar o tocar se elige la letra exacta (no hay división en sílabas automática).
- Un acorde muy largo sobre una sílaba corta abre un hueco dentro de la palabra (como en ChordPro).
- Líneas en mayúsculas como `SI MI` se tomarían por acordes al pegar (Do–Si en español); es raro.
