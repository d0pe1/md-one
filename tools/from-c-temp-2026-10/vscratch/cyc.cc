/* Instruction-count proxy: how many fx_rv1 calls per second of wall clock,
 * before and after. Same compiler, same flags, same machine, back to back. */
#include "../../temp/GitHub/fm1-laboratory/dsp/engine/fm1_drone.h"
#include <stdio.h>
#include <time.h>
using namespace fm1;
static fx_chan_t ch;
int main(){
    fx_chan_init(&ch); fx_chan_set_type(&ch,FX_VERB);
    fx_chan_set_slot_q8(&ch,1,75<<8); fx_chan_set_slot_q8(&ch,2,100<<8);
    const long N=40000000; int32_t wl,wr; volatile int32_t sink=0;
    struct timespec a,b; clock_gettime(CLOCK_MONOTONIC,&a);
    for(long i=0;i<N;i++){ fx_rv1(&ch,(int32_t)((i&255)-128)*100,
                                     (int32_t)((i&127)-64)*100,&wl,&wr); sink+=wl+wr; }
    clock_gettime(CLOCK_MONOTONIC,&b);
    double s=(double)(b.tv_sec-a.tv_sec)+1e-9*(double)(b.tv_nsec-a.tv_nsec);
    printf("  %ld fx_rv1 calls in %.3f s -> %.2f ns each  (sink %d)\n",N,s,s*1e9/N,(int)sink);
    return 0;
}
