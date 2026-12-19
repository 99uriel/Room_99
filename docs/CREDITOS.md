# Créditos

- **DRS Kit** — DrumGizmo y DRSDrums, publicado en sfzinstruments/DrumGizmo.DRSKit. Licencia CC-BY-4.0.
  Room 99 lo toca como batería virtual. El kit no va en este repositorio: se guarda en `herramientas/baterias/DRSKit`.
- **Demucs** (Meta, htdemucs_6s) — separa la maqueta en voz, guitarras, bajo, batería, piano y otros (MIT). Corre con PyTorch (BSD) en un Python aparte en `herramientas/demucs`; no va en este repositorio. Con la tarjeta NVIDIA usa la versión con CUDA (torch 2.14.1+cu126, la última que soporta tarjetas Pascal como la GTX 1050 Ti); sin ella, el procesador.
- **DeepFilterNet** — limpiador de voz (MIT / Apache-2.0).
- **Neural Amp Modeler** (Steven Atkinson) — el motor de NeuralAmpModelerCore v0.6.2 (MIT) toca los perfiles `.nam` del pedal Ampli NAM. Usa AudioDSPTools (MIT; su remuestreador viene de iPlug2, licencia zlib) y Eigen (MPL-2.0). El código va sin modificar en `third_party/nam`.
- **JUCE** (AGPLv3) y **Tracktion Engine** (GPLv3).
