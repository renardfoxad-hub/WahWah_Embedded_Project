// ============================================================================
// Wah-Wah : filtre passe-bande biquad (Q réglable) dont la fréquence
// centrale est balayée par un LFO sinusoïdal entre min_freq et max_freq.
// Même algorithme que compute() dans wahwahSoft.ipynb.
//
// VERSION OPTIMISÉE (étape 2j). Différences avec source_baseline/ :
//  1. LFO par accumulateur de phase entier 32 bits (DDS) au lieu de
//     t = n / fs puis sin(2*pi*f*t) : plus de division par échantillon,
//     argument du sinus toujours dans [0, 2*pi[, aucune dérive sur 30 s.
//  2. Constantes calculées une seule fois par appel (1/fs, 1/(2Q), ...).
//  3. Une seule division par échantillon (1/a0) au lieu de six.
//  4. Équation aux différences réordonnée : la partie qui ne dépend pas de
//     y[n-1] est calculée en avance, la boucle récursive ne contient plus
//     qu'une multiplication et une soustraction -> II plus faible.
//  5. Boucle pipelinée (#pragma HLS PIPELINE).
// ============================================================================
#include "wahwah.h"
#include <hls_math.h>

namespace {

const float TWO_PI = 6.28318530717958647692f;
const float PHASE_TO_RAD = 6.28318530717958647692f / 4294967296.0f; // 2*pi / 2^32

struct filter_state {
    float x1, x2, y1, y2;
    unsigned int phase;   // phase du LFO, 2^32 = un tour
};

struct filter_params {
    float inv_fs;         // 1 / sample_rate
    float inv_2q;         // 1 / (2 Q)
    float min_freq;
    float span;           // max_freq - min_freq
    unsigned int phase_inc;
};

filter_params make_params(int sample_rate, float min_freq, float max_freq,
                          float lfo_freq, float q) {
    filter_params p;
    const float fs = static_cast<float>(sample_rate);
    p.inv_fs   = 1.0f / fs;
    p.inv_2q   = 0.5f / q;
    p.min_freq = min_freq;
    p.span     = max_freq - min_freq;
    // incrément de phase = lfo_freq / fs * 2^32 (arrondi)
    p.phase_inc = static_cast<unsigned int>(lfo_freq * p.inv_fs * 4294967296.0f + 0.5f);
    return p;
}

void reset(filter_state &s) {
    s.x1 = 0.0f; s.x2 = 0.0f; s.y1 = 0.0f; s.y2 = 0.0f;
    s.phase = 0;
}

// Traite un échantillon (même calcul que la boucle for du notebook).
inline float process_sample(filter_state &s, const filter_params &p, float x) {
#pragma HLS INLINE
    // LFO normalisé entre 0 et 1
    const float angle = static_cast<float>(s.phase) * PHASE_TO_RAD;
    const float lfo = 0.5f * (1.0f + hls::sinf(angle));
    const float center_freq = p.min_freq + lfo * p.span;

    // Coefficients du passe-bande (b1 = 0, b2 = -b0)
    const float omega_c = TWO_PI * center_freq * p.inv_fs;
    const float alpha = hls::sinf(omega_c) * p.inv_2q;
    const float inv_a0 = 1.0f / (1.0f + alpha);
    const float b0 = alpha * inv_a0;
    const float a1 = -2.0f * hls::cosf(omega_c) * inv_a0;
    const float a2 = (1.0f - alpha) * inv_a0;

    // y = b0*x + b2*x2 - a1*y1 - a2*y2, réordonné :
    // seule la dernière ligne dépend de y[n-1] (chemin critique récursif)
    const float feedforward = b0 * (x - s.x2);
    const float partial = feedforward - a2 * s.y2;
    const float y = partial - a1 * s.y1;

    s.x2 = s.x1; s.x1 = x;
    s.y2 = s.y1; s.y1 = y;
    s.phase += p.phase_inc;   // débordement voulu : modulo 2^32
    return y;
}

inline int round_to_int(float v) {
    return (v >= 0.0f) ? static_cast<int>(v + 0.5f) : static_cast<int>(v - 0.5f);
}

} // namespace

// ---------------------------------------------------------------------------
// Étape 2c : fonction compute pure (utilisée par le testbench)
// ---------------------------------------------------------------------------
void wah_wah_compute(const float *input, float *output, int number_of_samples,
                     int sample_rate, float min_freq, float max_freq,
                     float lfo_freq, float q) {
    filter_state s;
    reset(s);
    const filter_params p = make_params(sample_rate, min_freq, max_freq, lfo_freq, q);
    for (int n = 0; n < number_of_samples; ++n) {
        output[n] = process_sample(s, p, input[n]);
    }
}

// ---------------------------------------------------------------------------
// Top function de l'IP
// ---------------------------------------------------------------------------
int wah_wah_filter_axi(hls::stream<axis_t> &input_stream,
                       hls::stream<axis_t> &output_stream,
                       int sample_rate, float min_freq, float max_freq,
                       float lfo_freq, float q, int reset_state) {
#pragma HLS INTERFACE mode=axis port=input_stream
#pragma HLS INTERFACE mode=axis port=output_stream
#pragma HLS INTERFACE mode=s_axilite port=sample_rate bundle=control
#pragma HLS INTERFACE mode=s_axilite port=min_freq bundle=control
#pragma HLS INTERFACE mode=s_axilite port=max_freq bundle=control
#pragma HLS INTERFACE mode=s_axilite port=lfo_freq bundle=control
#pragma HLS INTERFACE mode=s_axilite port=q bundle=control
#pragma HLS INTERFACE mode=s_axilite port=reset_state bundle=control
#pragma HLS INTERFACE mode=s_axilite port=return bundle=control

    // État conservé entre deux appels (traitement par blocs depuis PYNQ)
    static filter_state state = {0.0f, 0.0f, 0.0f, 0.0f, 0u};

    if (reset_state != 0) {
        reset(state);
    }

    const filter_params p = make_params(sample_rate, min_freq, max_freq, lfo_freq, q);

    bool last = false;
sample_loop:
    while (!last) {
#pragma HLS PIPELINE
        const axis_t in = input_stream.read();

        // TDATA réinterprété en entier signé 32 bits (PCM)
        const ap_int<32> pcm = in.data;
        const float x = static_cast<float>(pcm.to_int());

        const float y = process_sample(state, p, x);

        axis_t out;
        out.data = ap_int<32>(round_to_int(y));
        out.keep = in.keep;
        out.strb = in.strb;
        out.last = in.last;
        output_stream.write(out);

        last = in.last;
    }
    return 0;
}
