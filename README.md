# Room 99

DAW personal para grabar covers por capas: importas las pistas de la canción original,
grabas tu voz o tu guitarra una a la vez encima, le pones pedales y exportas.

## Cómo está hecho

| Parte | Lenguaje | Dónde |
|---|---|---|
| Motor de audio (grabar, reproducir, plugins VST3) | C++20 con [Tracktion Engine](https://github.com/Tracktion/tracktion_engine) y JUCE 9 | `third_party/tracktion_engine` |
| Núcleo de la app (sesión, pistas, transporte, medidores) | C++ | `source/Session.*`, `source/MainComponent.*`, `source/Main.cpp` |
| Pedales (efectos internos y VST3) | C++ | `source/Pedals.*` |
| Exportar WAV y medir LUFS / pico real | C++ | `source/Export.*`, `source/Loudness.*` |
| Interfaz | HTML, CSS y JavaScript (sin frameworks), dentro de WebView2 | `ui/` |
| Contrato entre interfaz y motor | — | `docs/CONTRATO.md` |
| Diseño aprobado ("La cinta") | — | `docs/diseno/cinta/`: `12c-carretes-asomados.png` (Pistas) y `13b-cuaderno-al-lado.png` (Letra) |

La interfaz se carga directo desde `ui/` mientras se desarrolla: se puede cambiar sin recompilar.
Si abres `ui/index.html` en un navegador normal, funciona con un motor simulado.

## Clonar

Tracktion Engine va como submódulo (y JUCE dentro de él, con una URL SSH). Para bajarlo todo por HTTPS:

```powershell
git clone https://github.com/99uriel/Room_99.git
cd Room_99
git -c url."https://github.com/".insteadOf="git@github.com:" submodule update --init --recursive --depth 1
```

El paquete de WebView2 no va en el repo: `build.ps1` lo baja solo de nuget.org la primera vez.

## Compilar

Requiere Visual Studio Build Tools 2019 con C++ (ya instalado) y la CMake portátil de
`..\herramientas`. Desde PowerShell, en esta carpeta:

```powershell
.\build.ps1 -Run
```

La app queda en `build\Release\Room99_artefacts\Release\Room 99.exe`.
Las sesiones se guardan en `sesiones\` y los datos del WebView en `.datos\`.

Las [pruebas de rendimiento](docs/RENDIMIENTO.md) usan audio sintético y la interfaz de demostración.

## Licencias

JUCE (AGPLv3 o licencia comercial) y Tracktion Engine (GPLv3 o licencia comercial).
Para uso personal sin distribuir la app no hace falta licencia comercial. Si algún día se
distribuye o vende, hay que publicar el código bajo GPL/AGPL o comprar las licencias.
