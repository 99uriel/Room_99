# Room 99 · auditoría de rendimiento

Base de comparación [main en 13c2e5c](https://github.com/99uriel/Room_99/commit/13c2e5c3bbc7228106c43c4c00fc6742ee9c17e4). Se revisaron las mediciones de audio, el intercambio de datos con WebView2 y el trabajo de la línea de tiempo durante la edición.

## Resultados locales

| Operación aislada | Base | Rama | Reducción |
|---|---:|---:|---:|
| Medir el WAV de una pasada de calibración | 1 281 ms | 306 ms | 76 % |
| Medir la mezcla previa al máster del Asistente, incluida la escritura temporal en la base | 1 490 ms | 1 109 ms | 26 % |
| Buscar 1 024 clips dos veces, incluida la creación del índice en la rama | 8,015 ms | 0,380 ms | 95 % |
| Respuesta JSON de volumen en la pista armada del demo largo | 477 bytes | 22 bytes | 95 % |

Son tiempos de etapas individuales. El tiempo total de calibrar o usar el Asistente también depende del render, los pedales y el número de pasadas. La prueba de clips excluye maquetación y dibujo. El tamaño JSON excluye el envoltorio de WebView2. No se midió la latencia del dispositivo de audio.

## Hallazgos y cambios

1. **Calibración.** La elección del preajuste usaba el balance espectral y descartaba la medición completa. Las pasadas de nivel y verificación usaban solo LUFS. Ahora se calcula únicamente lo que consume cada etapa. Si falla un render temporal, el máster recupera su modo normal.
2. **Asistente.** Se escribía `mezcla.wav` en flotante de 32 bits y se volvía a leer. Ahora se envía cada bloque mezclado al mismo medidor que usa la exportación. Para 210 s a 48 kHz en estéreo se evitan 80 640 000 bytes de audio escritos y otros tantos leídos. Las pistas individuales y el render con efectos de máster mantienen sus archivos. Se omiten las lecturas de pistas que ya terminaron.
3. **Edición.** Al arrastrar el volumen o el paneo se reconstruían todos los clips y golpes MIDI. La respuesta compacta opcional devuelve el identificador y el valor aplicado. Una respuesta anterior de otra perilla ya no sobrescribe el ajuste actual.
4. **Zoom y ondas.** Cada búsqueda recorría todas las pistas. Ahora se indexan una vez al aplicar el estado. Se depuran ondas de recortes anteriores y se descartan solicitudes pendientes al cambiar o restaurar un proyecto, incluso si se repiten nombres e identificadores. También se evita buscar la maqueta por cada pista al preparar el análisis de batería.

## Verificación y reproducción

Windows x64, MSVC 19.29, CMake 4.5.1, Ninja 1.10.2, Release y Node 24.22.3. Se usaron los submódulos fijados por el repositorio y WebView2 1.0.4402.50. Para repetir las pruebas, prepara las dependencias del [README](../README.md) y usa PowerShell de desarrollo x64 con Node 22.12 o posterior.

```powershell
.\build.ps1
$cmake = '..\herramientas\cmake-4.5.1-windows-x86_64\bin\cmake.exe'
& $cmake --build build/Release --target Room99AudioTests
.\build\Release\Room99AudioTests.exe --bench
node tests/ui.mjs --bench
```

- El ejecutable opcional y el script de Node ejecutan solo las pruebas funcionales si se omite `--bench`. El tiempo de audio es la mediana de siete repeticiones en orden rotativo sobre una señal sintética estéreo de 210 s a 48 kHz. El ensayo de búsquedas toma la mediana de once repeticiones con 32 pistas de 32 clips.
- Para la tabla se compiló también la función de medición de `13c2e5c` y se usó en las dos rutas de referencia. El ensayo incluido reproduce esas rutas con el medidor completo de la rama. Los tiempos varían con el procesador y la caché de disco.
- Se compararon 18 WAV mono y estéreo a 44,1, 48 y 96 kHz contra el medidor original. Las diferencias estuvieron por debajo de 0,00000001 LUFS y 0,000001 dB para ambos picos. Las pruebas incluyen silencio, bloques parciales, el umbral de 400 ms, un pico entre las últimas muestras y una referencia numérica de la base.
- En Chrome con `?demo=largo` se probaron volumen, zoom, corte, recorte, borrado y restauración simulada con identificadores repetidos. Las 12 pistas conservaron las 27 ondas previstas sin errores de JavaScript.
- En la primera configuración local, CMake interpretó mal el prefijo en español de `/showIncludes`. Ninja registró cero dependencias para `Clip.cpp` y reutilizó un objeto viejo. Una compilación limpia con el prefijo correcto en el entorno de prueba registró 916 dependencias, entre ellas `Loudness.h`. Si se reproduce, revisar `ninja -C build/Release -t deps CMakeFiles/Room99.dir/source/Clip.cpp.obj` y la codificación de la consola. La rama conserva la configuración de idioma del equipo.

## Seguimiento por prioridad

1. **Antes de integrar**, comparar las dos ramas con copias idénticas de un proyecto real, los mismos VST3 y la misma frecuencia. Cronometrar al menos tres ejecuciones completas con y sin elección de preajuste. Anotar mediana, pasadas, LUFS, pico real y pico de muestra al exportar. La prueba automatizada cubre el medidor y el flujo simulado. Quedan pendientes el hardware, los plugins y la escucha en WebView2.
2. **Durante la reproducción**, perfilar `Session::timerCallback` con 32 pistas. A 30 Hz, `hasDrums` recorre pistas y plugins. Medir antes de cachear ese resultado y, si compensa, invalidarlo al agregar, eliminar o deshacer una pista.
3. **En proyectos con muchas tomas**, medir `shown` y `takesOf` en `ui/timeline.js`. Siguen comparando solapes dentro de cada pista cuando se regenera su contenido. Separar esa medición del coste de buscar clips y del dibujo.
