#ifndef WAHWAH_H
#define WAHWAH_H

#include <hls_stream.h>
#include <ap_axi_sdata.h>
#include <ap_int.h>

// Mot AXI4-Stream de 32 bits : TDATA + TKEEP + TSTRB + TLAST.
// Pas de TUSER/TID/TDEST : l'AXI DMA ne les utilise pas.
typedef ap_axiu<32, 0, 0, 0> axis_t;

// ---------------------------------------------------------------------------
// Fonction "compute" pure (étape 2c) : traduction directe de compute() du
// notebook wahwahSoft.ipynb. Travaille sur des échantillons normalisés
// dans [-1, 1]. Elle n'est pas synthétisée seule : elle sert au testbench
// pour vérifier l'algorithme avant l'ajout des interfaces AXI.
// ---------------------------------------------------------------------------
void wah_wah_compute(
    const float *input,
    float *output,
    int number_of_samples,
    int sample_rate,
    float min_freq,
    float max_freq,
    float lfo_freq,
    float q
);

// ---------------------------------------------------------------------------
// Fonction principale de l'IP (top function).
//  - input_stream / output_stream : AXI4-Stream (reliés à l'AXI DMA)
//    échantillons PCM entiers signés 32 bits (échelle int16 du WAV).
//  - sample_rate, min_freq, max_freq, lfo_freq, q : registres AXI4-Lite.
//  - reset_state : 1 = remet à zéro l'état du filtre et la phase du LFO
//    avant de traiter le bloc ; 0 = continue depuis le bloc précédent.
//  - retour : 0 si le traitement s'est bien passé (registre ap_return).
// Le traitement d'un appel s'arrête sur l'échantillon qui porte TLAST.
// ---------------------------------------------------------------------------
int wah_wah_filter_axi(
    hls::stream<axis_t> &input_stream,
    hls::stream<axis_t> &output_stream,
    int sample_rate,
    float min_freq,
    float max_freq,
    float lfo_freq,
    float q,
    int reset_state
);

#endif
