#include "../../temp/GitHub/fm1-laboratory/dsp/engine/fm1_drone.h"
#include <stdio.h>
#include <math.h>
using namespace fm1;
#define SR 44100
static fx_rack_t r;
static double wet(uint8_t room,uint8_t decay,uint8_t p2,double hz){
    int32_t in_l[FM1_FX_CHANS],in_r[FM1_FX_CHANS]; double sq=0; long n=SR*4;
    fx_rack_init(&r); fx_chan_set_type(&r.ch[0],FX_VERB);
    fx_chan_set_slot_q8(&r.ch[0],1,(int32_t)room<<8);
    fx_chan_set_slot_q8(&r.ch[0],2,(int32_t)decay<<8);
    fx_chan_set_slot_q8(&r.ch[0],3,(int32_t)p2<<8);
    fx_chan_set_dest(&r.ch[0],DEST_OUT);
    for(uint32_t k=0;k<FM1_FX_CHANS;k++) in_l[k]=in_r[k]=0;
    for(long i=0;i<n;i++){int32_t ol=0,orr=0;uint8_t act[FM1_FX_CHANS];uint32_t na;
        int32_t s=(int32_t)(32000.0*sin(2.0*M_PI*hz*(double)i/SR));
        in_l[0]+=s; in_r[0]+=s;
        na=fx_rack_active(&r,act);
        fx_rack_sample(&r,r.cursor,act,na,in_l,in_r,&ol,&orr);
        r.cursor=(r.cursor+1u)&FM1_FX_LMASK;
        if(i>=SR*2) sq+=(double)ol*(double)ol;}
    return 20.0*log10(sqrt(sq/(double)(SR*2))/(32000.0/1.4142)+1e-9);
}
int main(){
  static const struct{const char*n;uint8_t room,p2;}R[]={{"ROOM   ",10,40},{"PLATE  ",45,40},{"HALL   ",75,40},{"SHIMMER",110,0}};
  static const double F[]={110,165,220,330,440,660,880,1320};
  printf("Swing of the wet level from DECAY 20 to 127, dB, at eight test tones.\n");
  printf("A level control that follows DECAY is a fault at EVERY frequency; the\n");
  printf("shipped sweep only ever asked at 220 Hz.\n\n");
  printf("              110    165    220    330    440    660    880   1320    mean |swing|\n");
  for(int i=0;i<4;i++){double acc=0; printf("  %s",R[i].n);
    for(int f=0;f<8;f++){double v=wet(R[i].room,127,R[i].p2,F[f])-wet(R[i].room,20,R[i].p2,F[f]);
      acc+=fabs(v); printf(" %6.1f",v);}
    printf("      %5.1f\n",acc/8);}
  return 0;
}
