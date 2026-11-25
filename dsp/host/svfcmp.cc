// Chamberlin vs TPT, on the same input, in isolation.
//
// The vowel_fof swap was 25.6 dB out on a case the Chamberlin got RIGHT, so
// the two bandpass taps do not carry the same gain. Inferring the relation
// from a five-formant shape's spectrum is what failed twice. This drives one
// filter of each topology with a sine at its own centre frequency and prints
// what comes out, which is the relation itself.
//
//   g++ -std=c++17 -O2 -I ../engine -I ../shared -o svfcmp svfcmp.cc && ./svfcmp

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "fm1_tpt.h"

namespace {

constexpr double kFs = 44100.0;
constexpr int    kQ  = 64;          // what `in - (bp >> 6)` gives

// Braids' bank, exactly as digital_oscillator.cc runs it: stmlib CLIP on both
// states every sample, damping as a >>6, and the coefficient from the same
// 2*sin(pi*fc/fs) the generator tabulates.
struct Chamberlin {
    int32_t lp = 0, bp = 0, f = 0;
    void set(double fc) {
        double x = fc / kFs;
        if (x > 1.0 / 8.0) x = 1.0 / 8.0;       // the generator's clamp
        f = (int32_t) (2.0 * std::sin(M_PI * x) * 32767.0);
    }
    int32_t step(int32_t in) {
        int32_t notch = in - (bp >> 6);
        lp += f * bp >> 15;
        if (lp < -32767) lp = -32767;
        if (lp >  32767) lp =  32767;
        int32_t hp = notch - lp;
        bp += f * hp >> 15;
        if (bp < -32767) bp = -32767;
        if (bp >  32767) bp =  32767;
        return bp;
    }
};

// Ours, driven the way the attempted port drove it.
struct Tpt {
    fm1_tpt_t t{};
    void set(double fc) {
        // fc -> 1/128 semitone, the domain fm1_tpt_g takes.
        double midi = 69.0 + 12.0 * std::log2(fc / 440.0);
        t.g = fm1_tpt_g((int32_t) (midi * 128.0));
        t.k = 4096 / kQ;                        // Q12, = 1/Q
        fm1_tpt_solve(&t);
    }
    int32_t step(int32_t in) {
        fm1_tpt_out_t o = fm1_tpt_tick_hot(&t, in << FM1_TPT_IN);
        return o.bp >> FM1_TPT_IN;
    }
};

// Peak output for a sine at the filter's own centre, after the resonance has
// settled.
template <typename F>
double peakAt(double fc, int32_t amp) {
    F f;
    f.set(fc);
    double peak = 0.0;
    const int n = 40000;
    for (int i = 0; i < n; ++i) {
        double s = std::sin(2.0 * M_PI * fc * i / kFs);
        int32_t out = f.step((int32_t) (amp * s));
        if (i > n / 2) {                        // after settling
            double a = std::fabs((double) out);
            if (a > peak) peak = a;
        }
    }
    return peak;
}

} // namespace

int main() {
    printf("fc Hz      amp   chamberlin        tpt     tpt/cham   dB\n");
    for (double fc : { 300.0, 700.0, 1500.0, 3000.0, 5000.0, 5400.0,
                       8000.0, 12000.0 }) {
        for (int32_t amp : { 1000, 8000 }) {
            double c = peakAt<Chamberlin>(fc, amp);
            double t = peakAt<Tpt>(fc, amp);
            double r = c > 0.0 ? t / c : 0.0;
            printf("%7.0f %7d %11.0f %10.0f %11.3f %7.1f\n",
                   fc, amp, c, t, r,
                   r > 0.0 ? 20.0 * std::log10(r) : -99.0);
        }
    }
    return 0;
}
