# Room 99: separa una canción con Demucs (htdemucs_6s), sin internet.
# Uso: python -I separar.py <entrada> <carpeta_salida> <archivo_de_avance>
# Escribe en la carpeta: voz, guitarra_ritmica, guitarra_lead, bajo, bateria, piano, otros (.wav, float)
# e info.json. El avance se escribe como un número 0..1; al terminar "OK", o "ERR <motivo>".
import json
import os
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
HF = HERE.parent.parent / "herramientas" / "demucs" / "hf"
os.environ["HF_HOME"] = str(HF)          # los modelos viven en D:, nunca en el caché de C:
os.environ["HF_HUB_OFFLINE"] = "1"
os.environ["HF_HUB_DISABLE_TELEMETRY"] = "1"

NAMES = {"vocals": "voz", "bass": "bajo", "drums": "bateria", "piano": "piano", "other": "otros"}


def split_guitars(g, th):
    """Reparte la guitarra por su lugar en el estéreo: lo que suena igual en los dos lados
    (el centro) va a la lead; lo abierto o doblado a los lados, a la rítmica."""
    if g.shape[0] < 2:
        return th.zeros_like(g), g
    n, hop = 4096, 1024
    win = th.hann_window(n)
    L = th.stft(g[0], n, hop, window=win, return_complex=True)
    R = th.stft(g[1], n, hop, window=win, return_complex=True)
    num = 2 * (L * R.conj()).real
    den = L.abs() ** 2 + R.abs() ** 2 + 1e-9
    k = th.ones(1, 1, 1, 9) / 9                        # suaviza ~0.2 s para que no "parpadee"
    num = th.nn.functional.conv2d(num[None, None], k, padding=(0, 4))[0, 0]
    den = th.nn.functional.conv2d(den[None, None], k, padding=(0, 4))[0, 0]
    centre = ((num / den - 0.55) / 0.35).clamp(0, 1)
    out = []
    for m in (centre, 1 - centre):
        out.append(th.stack([th.istft(X * m, n, hop, window=win, length=g.shape[1]) for X in (L, R)]))
    return out[0], out[1]                              # lead, rítmica


def main(src, out, prog):
    def report(text):
        # la app lee este archivo a cada rato: en Windows el cambio puede chocar con su lectura
        import time
        tmp = prog.with_suffix(".tmp")
        tmp.write_text(text, encoding="utf-8")
        for _ in range(100):
            try:
                tmp.replace(prog)
                return
            except PermissionError:
                time.sleep(0.03)
        if text == "OK":
            raise RuntimeError("no pude escribir el avance")

    report("0.01")
    import torch as th
    from demucs.api import Separator
    from demucs.audio import save_audio

    def cb(d):
        if d["state"] == "end":
            done = (d["model_idx_in_bag"] + d["segment_offset"] / max(1, d["audio_length"])) / d["models"]
            report("%.3f" % (0.05 + 0.85 * min(1.0, done)))

    # overlap 0.1 en vez de 0.25: un 25 % más rápido, con la misma separación a oído.
    # Con una tarjeta NVIDIA que PyTorch pueda usar, va en la GPU (varias veces más rápido).
    device = "cuda" if th.cuda.is_available() else "cpu"
    sep = Separator(model="htdemucs_6s", overlap=0.1, device=device, callback=cb)
    report("0.05")
    _, stems = sep.separate_audio_file(src)
    report("0.92")
    lead, rhythm = split_guitars(stems["guitar"], th)
    files = {NAMES[k]: v for k, v in stems.items() if k in NAMES}
    files["guitarra_lead"], files["guitarra_ritmica"] = lead, rhythm

    out.mkdir(parents=True, exist_ok=True)
    energy = {}
    for name, wav in files.items():
        energy[name] = float((wav ** 2).mean())
        tmp = out / (name + ".tmp.wav")
        save_audio(wav, tmp, sep.samplerate, clip="none", as_float=True)
        tmp.replace(out / (name + ".wav"))
    total = sum(energy.values()) or 1.0
    g = energy["guitarra_lead"] + energy["guitarra_ritmica"]
    info = {"share": {k: v / total for k, v in energy.items()},
            "leadShare": energy["guitarra_lead"] / g if g > 0 else 0.0}
    (out / "info.json").write_text(json.dumps(info), encoding="utf-8")
    report("OK")


if __name__ == "__main__":
    prog = Path(sys.argv[3])
    try:
        main(Path(sys.argv[1]), Path(sys.argv[2]), prog)
    except Exception as e:
        import time
        for _ in range(100):
            try:
                prog.write_text("ERR " + str(e).replace("\n", " ")[:300], encoding="utf-8")
                break
            except PermissionError:
                time.sleep(0.03)
        sys.exit(1)
