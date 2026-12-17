"""
Génère les fichiers de référence utilisés par le testbench HLS.

La fonction compute() est une copie EXACTE de la première cellule de
wahwahSoft.ipynb, et la préparation du signal reprend la deuxième cellule
(conversion mono + normalisation dans [-1, 1]).

Sorties (dans ../HLS/testbench/ par défaut) :
  - ref_input.txt  : échantillons d'entrée PCM int16 (un par ligne)
  - ref_output.txt : sortie de compute(), en flottant normalisé (un par ligne)
  - ref_params.txt : sample_rate min_freq max_freq lfo_freq Q

Usage :
  python make_reference.py [fichier.wav] [dossier_de_sortie]
"""
import sys
import time
from pathlib import Path

import numpy as np
import scipy.io.wavfile as wav


# ---------------------------------------------------------------------------
# Copie exacte de la cellule 1 de wahwahSoft.ipynb
# ---------------------------------------------------------------------------
def compute(input_signal, sample_rate, min_freq=500, max_freq=3000, lfo_freq=1.0, Q=1):
    t = np.arange(len(input_signal)) / sample_rate
    lfo = 0.5 * (1 + np.sin(2 * np.pi * lfo_freq * t))
    center_freq = min_freq + lfo * (max_freq - min_freq)

    output_signal = np.zeros_like(input_signal)
    x1, x2, y1, y2 = 0, 0, 0, 0

    for n, sample in enumerate(input_signal):
        omega_c = 2 * np.pi * center_freq[n] / sample_rate
        alpha = np.sin(omega_c) / (2 * Q)

        b0 = alpha
        b1 = 0
        b2 = -alpha
        a0 = 1 + alpha
        a1 = -2 * np.cos(omega_c)
        a2 = 1 - alpha

        b0 /= a0
        b1 /= a0
        b2 /= a0
        a1 /= a0
        a2 /= a0

        y = b0 * sample + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2

        x2 = x1
        x1 = sample
        y2 = y1
        y1 = y

        output_signal[n] = y

    return output_signal


def main():
    here = Path(__file__).resolve().parent
    wav_path = Path(sys.argv[1]) if len(sys.argv) > 1 else here / "PinkPanther30.wav"
    out_dir = Path(sys.argv[2]) if len(sys.argv) > 2 else here.parent / "HLS" / "testbench"
    out_dir.mkdir(parents=True, exist_ok=True)

    min_freq, max_freq, lfo_freq, Q = 500.0, 3000.0, 1.0, 1.0

    sample_rate, raw = wav.read(wav_path)
    if raw.ndim == 2:
        raw = raw.mean(axis=1)
    if raw.dtype != np.int16:
        raise TypeError("Ce script attend un WAV PCM int16 (comme PinkPanther30.wav).")

    pcm_int16 = raw.astype(np.int16)
    x = pcm_int16 / 32768.0                      # même normalisation que le notebook

    t0 = time.time()
    y = compute(x, sample_rate, min_freq, max_freq, lfo_freq, Q)
    print(f"compute() : {len(x)} échantillons en {time.time() - t0:.2f} s")

    np.savetxt(out_dir / "ref_input.txt", pcm_int16, fmt="%d")
    np.savetxt(out_dir / "ref_output.txt", y, fmt="%.9e")
    with open(out_dir / "ref_params.txt", "w") as f:
        f.write(f"{sample_rate} {min_freq} {max_freq} {lfo_freq} {Q}\n")

    print(f"Références écrites dans {out_dir}")
    print(f"  sample_rate={sample_rate}  N={len(x)}  max|y|={np.max(np.abs(y)):.4f}")


if __name__ == "__main__":
    main()
