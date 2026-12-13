#include "../../temp/GitHub/fm1-laboratory/dsp/engine/fm1_drone.h"
#include <stdio.h>
#include <math.h>
using namespace fm1;
#define SR 44100
static fx_rack_t r;
/* Band-limited saw, 1/n harmonics of f0 up to 10 kHz: a comb of calibrated
 * tones, so the tank's own comb is averaged over ~90 teeth (spec 3.0). */
static double saw(double f0,long i){
    double s=0; int nmax=(int)(10000.0/f0);
    for(int n=1;n<=nmax;n++) s+=sin(2.0*M_PI*n*f0*(double)i/SR)/n;
    return s;
}
static double wet(uint8_t room,uint8_t decay,uint8_t p2,double amp){
    int32_t in_l[FM1_FX_CHANS],in_r[FM1_FX_CHANS]; double sq=0,dsq=0; long n=SR*4;
    fx_rack_init(&r); fx_chan_set_type(&r.ch[0],FX_VERB);
    fx_chan_set_slot_q8(&r.ch[0],1,(int32_t)room<<8);
    fx_chan_set_slot_q8(&r.ch[0],2,(int32_t)decay<<8);
    fx_chan_set_slot_q8(&r.ch[0],3,(int32_t)p2<<8);
    fx_chan_set_dest(&r.ch[0],DEST_OUT);
    for(uint32_t k=0;k<FM1_FX_CHANS;k++) in_l[k]=in_r[k]=0;
    for(long i=0;i<n;i++){int32_t ol=0,orr=0;uint8_t act[FM1_FX_CHANS];uint32_t na;
        int32_t s=(int32_t)(17000.0*amp*saw(107.666,i));
        in_l[0]+=s; in_r[0]+=s;
        na=fx_rack_active(&r,act);
        fx_rack_sample(&r,r.cursor,act,na,in_l,in_r,&ol,&orr);
        r.cursor=(r.cursor+1u)&FM1_FX_LMASK;
        if(i>=SR*2){sq+=(double)ol*(double)ol; dsq+=(double)s*(double)s;}}
    return 20.0*log10(sqrt(sq/dsq)+1e-9);
}
int main(){
  static const struct{const char*n;uint8_t room,p2;}R[]={{"ROOM   ",10,40},{"PLATE  ",45,40},{"HALL   ",75,40},{"SHIMMER",110,0}};
  static const uint8_t D[]={20,40,60,80,100,127};
  printf("BAND-LIMITED SAW (f0 107.7 Hz, ~90 harmonics), wet dB vs dry.\n");
  printf("              DECAY");
  for(int j=0;j<6;j++) printf(" %6d",D[j]); printf("   swing\n");
  for(int i=0;i<4;i++){double lo=1e9,hi=-1e9; printf("    %s       ",R[i].n);
    for(int j=0;j<6;j++){double v=wet(R[i].room,D[j],R[i].p2,1.0);
      if(v<lo)lo=v; if(v>hi)hi=v; printf(" %6.1f",v);} printf("   %5.1f\n",hi-lo);}
  return 0;
}
