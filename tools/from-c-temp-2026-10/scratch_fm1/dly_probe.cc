/* scratch: the delay's feedback-path response and its TIME glide.
 * Host-only: double and libm are fine here. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "fm1_rack.h"

using namespace fm1;

#define SR 44100.0
#define Q15_SCALE 16000.0

/* --- the saw probe, as host/saw_probe.cc does it -------------------------- */
static double goertzel(const double *x, long n, long k)
{
    double w = 2.0*M_PI*(double)k/(double)n, cw = cos(w), sw = sin(w), c = 2.0*cw;
    double s1 = 0, s2 = 0;
    for (long i = 0; i < n; i++) { double s0 = x[i] + c*s1 - s2; s2 = s1; s1 = s0; }
    double re = s1 - s2*cw, im = s2*sw;
    return 2.0*sqrt(re*re + im*im)/(double)n;
}

struct dly_ctx { fx_rack_t r; int32_t peak; };

static double dly_tick(double x, void *vp)
{
    struct dly_ctx *c = (struct dly_ctx *)vp;
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS], ol = 0, orr = 0;
    uint8_t act[FM1_FX_CHANS];
    uint32_t nact;
    long v = lround(x * Q15_SCALE);
    if (v >  32767) v =  32767;
    if (v < -32768) v = -32768;
    for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;
    in_l[0] = (int32_t)v; in_r[0] = (int32_t)v;
    nact = fx_rack_active(&c->r, act);
    fx_rack_sample(&c->r, c->r.cursor, act, nact, in_l, in_r, &ol, &orr);
    c->r.cursor = (c->r.cursor + 1u) & FM1_FX_LMASK;
    { int32_t a = ol < 0 ? -ol : ol; if (a > c->peak) c->peak = a; }
    return (double)ol / Q15_SCALE;
}

/* Set up one delay channel on a comb peak: T = 4096 = exactly 10 periods of
 * 107.666 Hz, stage 0.  DELAY.md 5.0(1). */
static void dly_setup(struct dly_ctx *c, uint8_t fb, uint8_t damp)
{
    fx_rack_init(&c->r);
    fx_chan_set_slot_q8(&c->r.ch[0], 0, 127 << 8);        /* MIX: wet only */
    fx_chan_set_slot_q8(&c->r.ch[0], 2, (int32_t)fb << 8);
    fx_chan_set_slot_q8(&c->r.ch[0], 3, (int32_t)damp << 8);
    fx_chan_set_slot_q8(&c->r.ch[0], 4, 0);               /* SINGLE: both taps on T */
    fx_chan_set_type(&c->r.ch[0], FX_DELAY);
    fx_chan_set_dest(&c->r.ch[0], DEST_OUT);
    c->r.ch[0].d_tgt = c->r.ch[0].d_q8 = 4096 << 8;       /* not a table entry */
    c->r.ch[0].d_sh  = 0;
    c->peak = 0;
}

#define NH 180
static double g_db[NH + 1], g_hz[NH + 1];
static int    g_n;

static void measure(struct dly_ctx *c, int extra_laps)
{
    const long periods = 160, win = 65536;
    const double f0 = SR * (double)periods / (double)win;   /* 107.666 Hz */
    int nh = (int)floor(0.45 * SR / f0);
    if (nh > NH) nh = NH;
    double *src = (double *)malloc((size_t)win * sizeof(double));
    double *out = (double *)malloc((size_t)win * sizeof(double));
    double pk = 0;
    for (long i = 0; i < win; i++) {
        double t = (double)i/SR, s = 0;
        for (int n = 1; n <= nh; n++) s += sin(2.0*M_PI*(double)n*f0*t)/(double)n;
        src[i] = s; if (fabs(s) > pk) pk = fabs(s);
    }
    double g = 1.0/pk;
    for (long i = 0; i < win; i++) src[i] *= g;
    for (int p = 0; p < 2 + extra_laps; p++)
        for (long i = 0; i < win; i++) (void)dly_tick(src[i], c);
    c->peak = 0;
    for (long i = 0; i < win; i++) out[i] = dly_tick(src[i], c);
    g_n = nh;
    for (int n = 1; n <= nh; n++) {
        double e = g/(double)n;
        double m = goertzel(out, win, (long)n * periods);
        g_hz[n-1] = (double)n * f0;
        g_db[n-1] = 20.0*log10((m + 1e-18)/e);
    }
    free(src); free(out);
}

/* |H| = 1/(1 - k|D|)  =>  |D| = (1 - 1/|H|)/k  (DELAY.md D5) */
static void solve_D(uint8_t fbknob, const char *label)
{
    struct dly_ctx *c = (struct dly_ctx *)calloc(1, sizeof *c);
    double k = (double)(((int32_t)fbknob * 122) / 127) / 128.0;
    printf("\n  %s   (loop gain k = %.4f)\n", label, k);
    printf("    %-8s", "Hz");
    printf(" %9s %9s %9s %9s %9s\n", "DAMP 0", "DAMP 32", "DAMP 64", "DAMP 96", "DAMP 127");
    static double D[5][NH];
    const uint8_t KN[5] = { 0, 32, 64, 96, 127 };
    for (int j = 0; j < 5; j++) {
        dly_setup(c, fbknob, KN[j]);
        measure(c, 4);
        for (int i = 0; i < g_n; i++) {
            double H = pow(10.0, g_db[i]/20.0);
            D[j][i] = (1.0 - 1.0/H)/k;
        }
    }
    const int SHOW[] = { 1, 4, 9, 18, 28, 37, 46, 65, 92, 139, 176 };
    for (unsigned s = 0; s < sizeof SHOW/sizeof SHOW[0]; s++) {
        int i = SHOW[s] - 1;
        if (i >= g_n) continue;
        printf("    %8.0f", g_hz[i]);
        for (int j = 0; j < 5; j++)
            printf(" %9.2f", 20.0*log10(fabs(D[j][i]) + 1e-12));
        printf("\n");
    }
    /* -3 dB corner of each solved |D|, by interpolation on the dB curve */
    printf("    %-8s", "f(-3dB)");
    for (int j = 0; j < 5; j++) {
        double fc = -1;
        for (int i = 1; i < g_n; i++) {
            double a = 20.0*log10(fabs(D[j][i-1])+1e-12), b = 20.0*log10(fabs(D[j][i])+1e-12);
            if (a > -3.0 && b <= -3.0) { fc = g_hz[i-1] + (g_hz[i]-g_hz[i-1])*(a+3.0)/(a-b); break; }
        }
        if (fc < 0) printf(" %9s", ">19k"); else printf(" %9.0f", fc);
    }
    printf("\n    peak at the line boundary: %d\n", c->peak);
    free(c);
}

/* --- the TIME glide -------------------------------------------------------- */
static void glide(void)
{
    static struct dly_ctx c;
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS], ol, orr;
    uint8_t act[FM1_FX_CHANS];
    long n;

    printf("\nTIME glide: knob 0 -> 127, then 127 -> 0\n");
    printf("  FM1_FX_DSLEW = %d\n", FM1_FX_DSLEW);
    for (int dir = 0; dir < 2; dir++) {
        fx_rack_init(&c.r);
        fx_chan_set_slot_q8(&c.r.ch[0], 1, dir ? (127 << 8) : 0);
        fx_chan_set_type(&c.r.ch[0], FX_DELAY);
        fx_chan_set_dest(&c.r.ch[0], DEST_OUT);
        int32_t from = c.r.ch[0].d_q8;
        fx_chan_set_slot_q8(&c.r.ch[0], 1, dir ? 0 : (127 << 8));
        int32_t to = c.r.ch[0].d_tgt;
        for (uint32_t i = 0; i < FM1_FX_CHANS; i++) in_l[i] = in_r[i] = 0;
        for (n = 0; n < 4000000 && c.r.ch[0].d_q8 != to; n++) {
            uint32_t nact = fx_rack_active(&c.r, act);
            ol = orr = 0;
            fx_rack_sample(&c.r, c.r.cursor, act, nact, in_l, in_r, &ol, &orr);
            c.r.cursor = (c.r.cursor + 1u) & FM1_FX_LMASK;
        }
        printf("  %s: %6d -> %6d samples  (travel %8d Q8)  %8ld samples = %6.3f s\n",
               dir ? "127->0" : "0->127", from >> 8, to >> 8,
               labs((long)to - (long)from), n, (double)n / SR);
    }
}

int main(void)
{
    printf("delay probe: f0 107.666 Hz, T = 4096 (10 periods), stage 0, MIX 127\n");
    solve_D(64,  "FEEDBACK 64");
    solve_D(100, "FEEDBACK 100");
    glide();
    return 0;
}
