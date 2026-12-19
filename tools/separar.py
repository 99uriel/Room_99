# Room 99: separa la batería de una canción con Demucs (htdemucs), sin internet.
# Uso: python -I separar.py <entrada> <salida_bateria.wav> <archivo_de_avance>
# El avance se escribe como un número 0..1; al terminar "OK", o "ERR <motivo>".
import os
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
HF = HERE.parent.parent / "herramientas" / "demucs" / "hf"
os.environ["HF_HOME"] = str(HF)          # el modelo vive en D:, nunca en el caché de C:
os.environ["HF_HUB_OFFLINE"] = "1"
os.environ["HF_HUB_DISABLE_TELEMETRY"] = "1"


def main(src, dst, prog):
    def report(text):
        tmp = prog.with_suffix(".tmp")
        tmp.write_text(text, encoding="utf-8")
        tmp.replace(prog)

    report("0.01")
    from demucs.api import Separator
    from demucs.audio import save_audio

    def cb(d):
        if d["state"] == "end":
            done = (d["model_idx_in_bag"] + d["segment_offset"] / max(1, d["audio_length"])) / d["models"]
            report("%.3f" % (0.05 + 0.9 * min(1.0, done)))

    sep = Separator(model="htdemucs", callback=cb)
    report("0.05")
    _, stems = sep.separate_audio_file(src)
    tmp = dst.with_name(dst.stem + ".tmp.wav")
    save_audio(stems["drums"], tmp, sep.samplerate, clip="none", as_float=True)
    tmp.replace(dst)
    report("OK")


if __name__ == "__main__":
    prog = Path(sys.argv[3])
    try:
        main(Path(sys.argv[1]), Path(sys.argv[2]), prog)
    except Exception as e:
        prog.write_text("ERR " + str(e).replace("\n", " ")[:300], encoding="utf-8")
        sys.exit(1)
