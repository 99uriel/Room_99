# Room 99 · seguimiento de rendimiento

La rama `codex/auditoria-rendimiento` parte de `main` en `13c2e5c`. El [informe](docs/RENDIMIENTO.md) incluye mediciones, el procedimiento para repetirlas y lo que falta probar con el motor real.

## Retomar la revisión

Desde el clon de desarrollo, con el árbol limpio, comprueba qué entró en cada rama antes de integrar cambios.

```powershell
git fetch origin
git switch codex/auditoria-rendimiento
git status -sb
git log --left-right --oneline origin/main...HEAD
git diff --stat origin/main...HEAD
```

Si avanzó `main`, integra `origin/main` en la rama de trabajo y vuelve a pasar las pruebas del informe. Revisa especialmente los cambios simultáneos en `source/assistant/Assistant.cpp`, `source/master/Master.cpp`, `source/Session.cpp` y `ui/timeline.js`.

## Qué conservar

- La exportación y el Asistente necesitan LUFS y ambos picos. Solo la calibración puede omitir los picos. El medidor recibe bloques consecutivos y se finaliza una vez.
- La interfaz y el motor siguen el [contrato](docs/CONTRATO.md). Las respuestas compactas de `setTrack` son opcionales. Las ediciones estructurales pasan por `setState` para renovar el índice de clips.
- La primera comprobación pendiente es cronometrar la calibración y el Asistente completos sobre la misma copia de un proyecto multipista en ambas ramas. Registrar los tiempos y los resultados de audio en el PR.
