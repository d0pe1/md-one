#include <stdio.h>
#include <math.h>
#include "fm1_rack.h"
using namespace fm1;
static double fc_of(const fx_chan_t *c)
{ double g1 = (double)c->damp.g1 / 16777216.0; return atan(g1/(1.0-g1)) * 44100.0 / M_PI; }
int main(void)
{
    printf("HICUT knob -> the damping one-pole's corner, from its coefficient\n");
    const int K[] = { 0, 16, 32, 48, 63, 64, 80, 96, 112, 127 };
    for (unsigned i = 0; i < sizeof K/sizeof K[0]; i++) {
        fx_chan_t c; fx_chan_init(&c); c.type = FX_DELAY;
        fx_chan_set_slot_q8(&c, 3, (int32_t)K[i] << 8);
        printf("  knob %3d  pitch %5d  %8.1f Hz\n", K[i], fm1_fx_damp_pitch((int32_t)K[i] << 8), fc_of(&c));
    }
    { fx_chan_t c; fx_chan_init(&c);
      printf("  untouched fx_chan_init default      %8.1f Hz\n", fc_of(&c)); }
    { fx_chan_t c; fx_chan_init(&c); fx_chan_set_type(&c, FX_DELAY);
      printf("  after fx_chan_set_type(FX_DELAY)    %8.1f Hz\n", fc_of(&c)); }
    /* what knob reproduces the OLD fixed coefficient, set_pitch(108*128)? */
    { fm1_tpt1_t t; fm1_tpt1_init(&t); fm1_tpt1_set_pitch(&t, 108*128);
      double g1 = (double)t.g1/16777216.0;
      double f = atan(g1/(1.0-g1))*44100.0/M_PI;
      /* invert the map: pitch = (61 + 12 log2(f/440))*128 */
      double pitch = (61.0 + 12.0*log2(f/440.0))*128.0;
      double knob = (pitch - FM1_FX_DAMP_P0) * (127.0*256.0)
                  / (double)(FM1_FX_DAMP_P1 - FM1_FX_DAMP_P0) / 256.0;
      printf("\n  the OLD fixed corner was %.1f Hz; on this map that is knob %.2f\n", f, knob);
      double p4186 = (61.0 + 12.0*log2(4186.01/440.0))*128.0;
      double k4186 = (p4186 - FM1_FX_DAMP_P0) * (127.0*256.0)
                   / (double)(FM1_FX_DAMP_P1 - FM1_FX_DAMP_P0) / 256.0;
      printf("  4186 Hz (what the old comment and DELAY.md 2.3 claim) is knob %.2f\n", k4186);
    }
    return 0;
}
