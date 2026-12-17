// ============================================================================
// Testbench du Wah-Wah.
//
// Compare l'IP au notebook Python d'origine (wahwahSoft.ipynb) grâce aux
// fichiers produits par Python/make_reference.py :
//   ref_params.txt  : sample_rate min_freq max_freq lfo_freq Q
//   ref_input.txt   : échantillons PCM int16 du WAV
//   ref_output.txt  : sortie de compute() (flottants normalisés dans [-1, 1])
//
// Partie A (étape 2c) : fonction compute pure wah_wah_compute(), sans AXI.
// Partie B (étape 2g) : top function wah_wah_filter_axi() avec AXI4-Stream,
//   traitement en plusieurs blocs comme dans le notebook PYNQ
//   (reset_state = 1 sur le premier bloc, 0 ensuite), contrôle de TLAST,
//   TKEEP, du nombre d'échantillons et de la valeur de retour (0).
//
// En C simulation, tout le fichier audio (661 500 échantillons) est testé.
// En co-simulation RTL, seuls les premiers échantillons sont testés
// (sinon la simulation dure des heures) : voir TB_MAX_SAMPLES.
// ============================================================================
#include "wahwah.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#ifndef TB_MAX_SAMPLES
#ifdef __RTL_SIMULATION__
#define TB_MAX_SAMPLES 4000
#else
#define TB_MAX_SAMPLES 0          // 0 = tout le fichier
#endif
#endif

#ifndef TB_CHUNK_SAMPLES
#ifdef __RTL_SIMULATION__
#define TB_CHUNK_SAMPLES 1500
#else
#define TB_CHUNK_SAMPLES 262144   // même taille de bloc que le notebook PYNQ
#endif
#endif

// Tolérances (signal normalisé, amplitude max de la sortie ~0.18)
static const double TOL_MAX_ABS_COMPUTE = 1.0e-4;  // float32 vs float64
static const double TOL_MAX_ABS_AXI     = 1.0e-4;  // + arrondi à l'entier
static const double TOL_RMS_COMPUTE     = 1.0e-5;
static const double TOL_RMS_AXI         = 2.0e-5;  // pas de quantification 1/32768
// Le SNR est affiché à titre indicatif : au début du morceau le signal est
// presque nul, le SNR n'y a donc pas de sens (cas de la co-simulation).

static const double PCM_SCALE = 32768.0;  // même normalisation que le notebook

// ---------------------------------------------------------------------------
static bool open_ref(std::ifstream &f, const std::string &name) {
    const char *dirs[] = {"", "./", "../", "../../", "../../../", "testbench/"};
    for (const char *d : dirs) {
        f.open(std::string(d) + name);
        if (f.is_open()) return true;
        f.clear();
    }
    std::cerr << "Impossible d'ouvrir " << name
              << " (l'ajouter comme fichier de testbench)." << std::endl;
    return false;
}

struct error_stats {
    double max_abs = 0.0;
    long   max_index = 0;
    double sum_err2 = 0.0;
    double sum_ref2 = 0.0;
    void add(long i, double ref, double got) {
        const double e = got - ref;
        if (std::fabs(e) > max_abs) { max_abs = std::fabs(e); max_index = i; }
        sum_err2 += e * e;
        sum_ref2 += ref * ref;
    }
    double snr_db() const {
        if (sum_err2 == 0.0) return 999.0;
        return 10.0 * std::log10(sum_ref2 / sum_err2);
    }
    double rms(long n) const { return std::sqrt(sum_err2 / n); }
};

static void print_stats(const char *title, const error_stats &s, long n) {
    std::printf("%s\n", title);
    std::printf("  échantillons comparés : %ld\n", n);
    std::printf("  erreur max absolue    : %.3e (à n = %ld)\n", s.max_abs, s.max_index);
    std::printf("  erreur RMS            : %.3e\n", s.rms(n));
    std::printf("  SNR vs Python         : %.1f dB\n", s.snr_db());
}

// ---------------------------------------------------------------------------
int main() {
    int errors = 0;

    // ---- Lecture des références ------------------------------------------
    std::ifstream fparams, fin, fout;
    if (!open_ref(fparams, "ref_params.txt") || !open_ref(fin, "ref_input.txt") ||
        !open_ref(fout, "ref_output.txt")) {
        return 1;
    }

    int sample_rate;
    float min_freq, max_freq, lfo_freq, q;
    fparams >> sample_rate >> min_freq >> max_freq >> lfo_freq >> q;

    std::vector<int> pcm;
    std::vector<double> ref;
    int v;
    double r;
    while (fin >> v) pcm.push_back(v);
    while (fout >> r) ref.push_back(r);

    if (pcm.size() != ref.size() || pcm.empty()) {
        std::cerr << "Fichiers de référence incohérents." << std::endl;
        return 1;
    }

    long n_total = static_cast<long>(pcm.size());
    if (TB_MAX_SAMPLES > 0 && n_total > TB_MAX_SAMPLES) n_total = TB_MAX_SAMPLES;

    std::printf("Paramètres : fs=%d Hz, min=%.1f Hz, max=%.1f Hz, LFO=%.2f Hz, Q=%.2f\n",
                sample_rate, min_freq, max_freq, lfo_freq, q);
    std::printf("Échantillons testés : %ld\n\n", n_total);

    // ---- Partie A : fonction compute pure (étape 2c) ---------------------
    {
        std::vector<float> x(n_total), y(n_total);
        for (long i = 0; i < n_total; ++i) x[i] = static_cast<float>(pcm[i] / PCM_SCALE);

        wah_wah_compute(x.data(), y.data(), static_cast<int>(n_total), sample_rate,
                        min_freq, max_freq, lfo_freq, q);

        error_stats s;
        for (long i = 0; i < n_total; ++i) s.add(i, ref[i], y[i]);
        print_stats("[A] wah_wah_compute() vs compute() Python", s, n_total);

        if (s.max_abs > TOL_MAX_ABS_COMPUTE || s.rms(n_total) > TOL_RMS_COMPUTE) {
            std::printf("  -> ÉCHEC\n\n");
            ++errors;
        } else {
            std::printf("  -> OK\n\n");
        }
    }

    // ---- Partie B : IP avec interfaces AXI (étape 2g) --------------------
    {
        std::vector<int> hw(n_total);
        long produced = 0;
        int calls = 0;

        for (long start = 0; start < n_total; start += TB_CHUNK_SAMPLES) {
            const long stop = (start + TB_CHUNK_SAMPLES < n_total) ? start + TB_CHUNK_SAMPLES : n_total;

            hls::stream<axis_t> in_stream("input_stream");
            hls::stream<axis_t> out_stream("output_stream");

            for (long i = start; i < stop; ++i) {
                axis_t w;
                w.data = ap_int<32>(pcm[i]);
                w.keep = -1;
                w.strb = -1;
                w.last = (i == stop - 1) ? 1 : 0;
                in_stream.write(w);
            }

            const int ret = wah_wah_filter_axi(in_stream, out_stream, sample_rate,
                                               min_freq, max_freq, lfo_freq, q,
                                               calls == 0 ? 1 : 0);
            ++calls;
            if (ret != 0) {
                std::printf("  valeur de retour %d au lieu de 0 (bloc %d)\n", ret, calls);
                ++errors;
            }
            if (!in_stream.empty()) {
                std::printf("  flux d'entrée non entièrement consommé (bloc %d)\n", calls);
                ++errors;
            }

            long i = start;
            while (!out_stream.empty()) {
                const axis_t w = out_stream.read();
                if (i >= stop) { ++i; continue; }
                const ap_int<32> s = w.data;
                hw[i] = s.to_int();
                if (w.keep != 0xF) {
                    std::printf("  TKEEP incorrect à n=%ld\n", i);
                    ++errors;
                }
                const bool expected_last = (i == stop - 1);
                if (static_cast<bool>(w.last) != expected_last) {
                    std::printf("  TLAST incorrect à n=%ld\n", i);
                    ++errors;
                }
                ++i;
            }
            if (i != stop) {
                std::printf("  bloc %d : %ld sorties au lieu de %ld\n", calls, i - start, stop - start);
                ++errors;
            }
            produced += stop - start;
        }

        error_stats s;
        for (long i = 0; i < n_total; ++i) s.add(i, ref[i], hw[i] / PCM_SCALE);
        std::printf("[B] wah_wah_filter_axi() (AXI-Stream, %d blocs) vs compute() Python\n", calls);
        print_stats("", s, n_total);
        (void)produced;

        if (s.max_abs > TOL_MAX_ABS_AXI || s.rms(n_total) > TOL_RMS_AXI) {
            std::printf("  -> ÉCHEC\n\n");
            ++errors;
        } else {
            std::printf("  -> OK\n\n");
        }

        // Sortie de l'IP, utile pour les figures du rapport
        std::ofstream dump("tb_output_axi.txt");
        for (long k = 0; k < n_total; ++k) dump << hw[k] << "\n";

        std::printf("Premiers échantillons (entrée PCM | Python x32768 | IP) :\n");
        for (long k = 0; k < 8 && k < n_total; ++k) {
            std::printf("  n=%ld  %6d | %10.2f | %6d\n", k, pcm[k], ref[k] * PCM_SCALE, hw[k]);
        }
    }

    if (errors == 0) {
        std::printf("\nTEST PASSED\n");
        return 0;
    }
    std::printf("\nTEST FAILED (%d erreur(s))\n", errors);
    return 1;
}
