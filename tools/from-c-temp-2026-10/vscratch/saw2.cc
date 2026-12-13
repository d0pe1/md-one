#include "../../temp/GitHub/fm1-laboratory/dsp/engine/fm1_drone.h"
#include <stdio.h>
#include <math.h>
using namespace fm1;
#define SR 44100
static fx_rack_t r;
static double saw(double f0,long i){double s=0;int nmax=(int)(10000.0/f0);
    for(int n=1;n<=nmax;n++) s+=sin(2.0*M_PI*n*f0*(double)i/SR)/n; return s;}
static double wet(uint8_t room,uint8_t decay,uint8_t p2,double amp,int *clip){
    int32_t in_l[FM1_FX_CHANS],in_r[FM1_FX_CHANS]; double sq=0,dsq=0; long n=SR*4;
    int32_t pk=0;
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
        if(i>=SR*2){sq+=(double)ol*(double)ol; dsq+=(double)s*(double)s;
                    int32_t a=ol<0?-ol:ol; if(a>pk) pk=a;}}
    if(clip)*clip=pk;
    return 20.0*log10(sqrt(sq/dsq)+1e-9);
}
int main(){
  static const struct{const char*n;uint8_t room,p2;}R[]={{"ROOM   ",10,40},{"PLATE  ",45,40},{"HALL   ",75,40},{"SHIMMER",110,0}};
  printf("SAW swing DECAY 20->127, at full level and 20 dB down.\n");
  printf("            swing@1.0  swing@0.1   wetpeak@1.0 D127 (32767 = bus FS)\n");
  for(int i=0;i<4;i++){int pk;
    double a=wet(R[i].room,20,R[i].p2,1.0,0), b=wet(R[i].room,127,R[i].p2,1.0,&pk);
    double c=wet(R[i].room,20,R[i].p2,0.1,0), d=wet(R[i].room,127,R[i].p2,0.1,0);
    printf("  %s   %6.1f     %6.1f        %7d\n",R[i].n,b-a,d-c,pk);}
  return 0;
}
