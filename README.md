# Wah-Wah accéléré sur FPGA — PYNQ-Z2

**Auteurs :** Julien Gérémie · Adrien Renard
**Cours :** Embedded Systems — Laboratory project (UMONS)
**Vidéo de démonstration :** [WahWah — démonstration complète](https://youtu.be/FhSpyCqcQzc)

Ce projet réalise l'effet audio **Wah-Wah** sous forme d'IP matérielle sur la carte **PYNQ-Z2** (Zynq-7020). Nous avons suivi le tutoriel [8 - Wahwah Tutorial](https://github.com/umons-semi/Embedded-systems-Tutorials/tree/main/8%20-%20Wahwah%20Tutorial).

Le filtre est écrit en C++, synthétisé avec **Vitis HLS 2023.2**, puis intégré dans un design **Vivado 2023.2** avec un AXI DMA. Il est piloté depuis un notebook Jupyter avec la bibliothèque **PYNQ**. Le résultat est comparé au notebook Python d'origine.

```text
WAV → buffer DDR → DMA MM2S → wah_wah_filter_axi (HLS) → DMA S2MM → buffer DDR → WAV filtré
                         ARM : paramètres + ap_start via AXI4-Lite
```

![Architecture](architecture_wahwah.png)

---

## Résultats

| Plateforme | Temps pour 30 s d'audio (661 500 échantillons) | Accélération |
|---|---|---|
| Python sur la PYNQ-Z2 (ARM Cortex-A9, `wahwahSoft.ipynb`) | 80,6 s | 1× |
| **FPGA PYNQ-Z2 (DMA + IP, `wahwahHardware.ipynb`)** | **55,2 ms** | **≈ 1 400×** |

- **Débit mesuré** : 12,0 M échantillons/s, soit 544 fois le temps réel. C'est cohérent avec la synthèse : 100 MHz divisés par un intervalle d'initiation de 8 cycles donnent 12,5 M échantillons/s.
- **Exactitude** : la sortie du FPGA est identique à celle du notebook Python. L'erreur maximale est de 4,2·10⁻⁵ sur un signal normalisé dans [−1, 1], avec un SNR de 67 dB. Les fichiers WAV logiciel et matériel diffèrent d'au plus 2 LSB sur 32 768.
- **Valeur de retour** : l'IP renvoie bien `ap_return = 0`.

---

## Algorithme

Il est identique à la fonction `compute()` de `Python/wahwahSoft.ipynb`. Pour chaque échantillon *n* :

1. **LFO** : `lfo = 0.5 · (1 + sin(2π · lfo_freq · n / fs))`
2. **Fréquence centrale** : `fc = min_freq + lfo · (max_freq − min_freq)`
3. **Coefficients du filtre passe-bande biquad** : `ω = 2π·fc/fs`, `α = sin ω / (2Q)`, `b0 = α/a0`, `b2 = −α/a0`, `a1 = −2cos ω/a0`, `a2 = (1−α)/a0`, avec `a0 = 1+α`
4. **Équation aux différences** : `y[n] = b0·x[n] + b2·x[n−2] − a1·y[n−1] − a2·y[n−2]`

Paramètres utilisés : `min_freq = 500 Hz`, `max_freq = 3000 Hz`, `lfo_freq = 1 Hz`, `Q = 1`, `fs = 22 050 Hz`.

---

## Organisation du dépôt

```text
├── README.md
├── architecture_wahwah.png
├── Python/
│   ├── wahwahSoft.ipynb             notebook logiciel d'origine (exécuté sur la PYNQ-Z2)
│   ├── make_reference.py            génère les fichiers de référence du testbench
│   ├── PinkPanther30.wav            audio d'entrée
│   └── PinkPanther30_filtered.wav   sortie du notebook logiciel
├── HLS/
│   ├── source/                      wahwah.cpp, wahwah.h
│   ├── testbench/                   wahwah_tb.cpp + ref_params / ref_input / ref_output .txt
│   ├── reports/                     rapport de synthèse, logs de C simulation et de co-simulation
│   ├── ip/                          IP exportée (xilinx_com_hls_wah_wah_filter_axi_1_0.zip)
│   └── vitis_config/                hls_config.cfg, vitis-comp.json (composant Vitis)
├── Vivado/
│   ├── design_1.bit / design_1.hwh  bitstream et description matérielle
│   ├── project_archive.zip          projet Vivado (.xpr + block design) + dépôt d'IP
│   ├── scripts/design.tcl           export Tcl du block design
│   ├── scripts/design_1.bd          block design
│   └── reports/                     utilisation et timing après implémentation
└── PYNQ/
    ├── wahwahHardware.ipynb         notebook exécuté sur la carte (figures et temps)
    ├── design_1.bit / design_1.hwh  overlay à copier à côté du notebook
    └── PinkPanther30_hardware.wav   sortie du FPGA
```

---

## 1. Référence logicielle

Nous avons exécuté `Python/wahwahSoft.ipynb` sur la carte. La première cellule contient `compute()`, la partie à accélérer. La seconde lit le WAV, applique le filtre, sauvegarde le résultat et affiche le signal. Le traitement de 30 s d'audio prend **80,6 s** sur le processeur ARM.

`Python/make_reference.py` reprend exactement cette fonction pour produire les fichiers `ref_*.txt` utilisés par le testbench HLS.

## 2. IP HLS (Vitis Unified IDE 2023.2)

Réglages du composant HLS :
- puce `xc7z020clg400-1` ;
- horloge de 10 ns (100 MHz) ;
- flow target « Vivado IP » ;
- fonction principale `wah_wah_filter_axi`.

### Interfaces

| Port | Interface | Rôle |
|---|---|---|
| `input_stream` | AXI4-Stream 32 bits | échantillons PCM entiers signés, envoyés par le DMA (MM2S) |
| `output_stream` | AXI4-Stream 32 bits | échantillons filtrés, renvoyés au DMA (S2MM) ; TLAST recopié |
| `sample_rate`, `min_freq`, `max_freq`, `lfo_freq`, `q` | AXI4-Lite | paramètres du filtre |
| `reset_state` | AXI4-Lite | 1 = remise à zéro de l'état du filtre et du LFO |
| `return` | AXI4-Lite | `ap_start` / `ap_done`, `ap_return = 0` |

### Choix d'implémentation

- Le LFO est calculé par un accumulateur de phase 32 bits. Il n'y a pas de division par échantillon, ni de dérive sur 30 s.
- Il ne reste qu'une seule division par échantillon : `1/a0`.
- L'équation récursive est réordonnée pour que seul `a1·y[n−1]` reste dans la boucle de rétroaction.
- La boucle `sample_loop` est pipelinée.
- L'état du filtre est conservé entre deux appels. Le traitement peut donc se faire en plusieurs blocs.

### Vérification

Le testbench compare l'IP à la sortie du notebook Python sur les 661 500 échantillons, en deux parties :
- **[A]** la fonction de calcul seule, sans interface ;
- **[B]** la fonction principale avec AXI-Stream, traitée en 3 blocs. On vérifie aussi TLAST, TKEEP et la valeur de retour.

| | Erreur max | Erreur RMS | SNR | Résultat |
|---|---|---|---|---|
| [A] calcul seul | 3,2·10⁻⁵ | 2,0·10⁻⁶ | 80,2 dB | OK |
| [B] IP avec AXI | 4,2·10⁻⁵ | 8,9·10⁻⁶ | 67,2 dB | OK |

Résultat : **`TEST PASSED`** en simulation C et en co-simulation RTL (voir `HLS/reports/`).

### Synthèse (`HLS/reports/wah_wah_filter_axi_csynth.rpt`)

| Horloge cible | Période estimée | Fmax estimée | II de `sample_loop` | Latence d'une itération | BRAM | DSP | FF | LUT |
|---|---|---|---|---|---|---|---|---|
| 10 ns (100 MHz) | 8,567 ns | ≈ 117 MHz | 8 | 128 cycles | 0 | 23 (10 %) | 5 843 (5 %) | 7 886 (14 %) |

L'intervalle d'initiation ne peut pas descendre à 1 : y[n] dépend de y[n−1], ce qui impose d'attendre le résultat précédent (une multiplication et une soustraction flottantes).

## 3. Design Vivado 2023.2

Le block design (`Vivado/scripts/design.tcl`) contient :
- **ZYNQ7 Processing System** : preset de la carte PYNQ-Z2, port `S_AXI_HP0` activé, horloge FCLK_CLK0 à 100 MHz ;
- **AXI DMA** : sans scatter-gather, registre de longueur sur 26 bits (transferts jusqu'à 64 Mo) ;
- **`wah_wah_filter_axi_0`** : l'IP HLS ;
- deux **AXI Interconnect** : `ps7_0_axi_periph` pour le contrôle AXI-Lite du DMA et de l'IP, `axi_mem_intercon` pour l'accès du DMA à la mémoire DDR via HP0 ;
- **Processor System Reset**.

Les flux sont reliés ainsi : `M_AXIS_MM2S` du DMA vers `input_stream`, puis `output_stream` vers `S_AXIS_S2MM`.

Après implémentation, le timing est respecté (WNS = +0,879 ns). Utilisation des ressources :
- 7 263 LUT (13,7 %) ;
- 8 555 registres (8,0 %) ;
- 23 DSP (10,5 %) ;
- 2 BRAM (1,4 %).

## 4. Exécution sur la carte

Copier dans un même dossier Jupyter de la PYNQ-Z2 :
- `PYNQ/wahwahHardware.ipynb` ;
- `PYNQ/design_1.bit` et `PYNQ/design_1.hwh`, qui doivent avoir le **même nom de base** ;
- `Python/PinkPanther30.wav`.

Exécuter ensuite le notebook. Il :
1. charge l'overlay et vérifie que l'IP et le DMA sont bien dans `ip_dict` ;
2. écrit les paramètres dans les registres AXI-Lite (les flottants sont écrits bit à bit) ;
3. alloue les buffers d'entrée et de sortie en mémoire DDR avec `pynq.allocate` ;
4. lance les deux transferts DMA, démarre l'IP (`ap_start`) et attend la fin ;
5. sauvegarde le WAV filtré et affiche la même figure que le notebook logiciel, ainsi que le spectre et le spectrogramme ;
6. recalcule la référence Python sur l'ARM pour comparer les résultats et les temps.

---

## Outils

PYNQ-Z2 (Zynq-7020) · Vitis Unified IDE 2023.2 · Vivado 2023.2 · PYNQ · Python 3 (NumPy, SciPy, Matplotlib)
