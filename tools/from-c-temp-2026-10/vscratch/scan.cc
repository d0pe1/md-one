#include "../../temp/GitHub/fm1-laboratory/dsp/engine/fm1_drone.h"
#include <stdio.h>
#include <math.h>
using namespace fm1;
#define SR 44100
static fx_rack_t r;
static uint32_t rs=12345u;
static int32_t rnd(void){rs=rs*1664525u+1013904223u;return (int32_t)((int16_t)(rs>>16));}
/* dstr is forced in after the slot is set, so one binary scans the lot. */
static double run(uint8_t room,uint8_t decay,uint8_t p2,int dstr,double amp,int noise){
    int32_t in_l[FM1_FX_CHANS],in_r[FM1_FX_CHANS]; double sq=0,dsq=0; long n=SR*6;
    fx_rack_init(&r); fx_chan_set_type(&r.ch[0],FX_VERB);
    fx_chan_set_slot_q8(&r.ch[0],1,(int32_t)room<<8);
    fx_chan_set_slot_q8(&r.ch[0],2,(int32_t)decay<<8);
    fx_chan_set_slot_q8(&r.ch[0],3,(int32_t)p2<<8);
    fx_chan_set_dest(&r.ch[0],DEST_OUT);
    r.ch[0].rv_dstr=(uint16_t)dstr; fx_rv_regain(&r.ch[0]);
    for(uint32_t k=0;k<FM1_FX_CHANS;k++) in_l[k]=in_r[k]=0;
    rs=12345u;
    for(long i=0;i<n;i++){int32_t ol=0,orr=0;uint8_t act[FM1_FX_CHANS];uint32_t na;
        int32_t s=noise?(int32_t)(amp*(double)(rnd()/2))
                       :(int32_t)(32000.0*amp*sin(2.0*M_PI*220.0*(double)i/SR));
        in_l[0]+=s; in_r[0]+=s;
        na=fx_rack_active(&r,act);
        fx_rack_sample(&r,r.cursor,act,na,in_l,in_r,&ol,&orr);
        r.cursor=(r.cursor+1u)&FM1_FX_LMASK;
        if(i>=SR*3){sq+=(double)ol*(double)ol; dsq+=(double)s*(double)s;}}
    return 20.0*log10(sqrt(sq/dsq)+1e-9);
}
int main(){
  static const struct{const char*n;uint8_t room,p2;}R[]={{"ROOM   ",10,40},{"PLATE  ",45,40},{"HALL   ",75,40},{"SHIMMER",110,0}};
  static const int S[]={0,512,1024,1536,2048,2560,3072,3591,4096};
  static const uint8_t D[]={0,20,40,60,80,100,115,127};
  printf("For each room and DSTR: noise swing across DECAY 0..127 (want 0),\n");
  printf("and the compression at DECAY 20 (full input vs 20 dB down; want 0).\n\n");
  for(int i=0;i<4;i++){
    printf("  %s   DSTR   noise-spread   compression@D20   compression@D127\n",R[i].n);
    for(int k=0;k<9;k++){double lo=1e9,hi=-1e9;
      for(int j=0;j<8;j++){double v=run(R[i].room,D[j],R[i].p2,S[k],1.0,1);
        if(v<lo)lo=v; if(v>hi)hi=v;}
      double c20=run(R[i].room,20,R[i].p2,S[k],0.1,0)-run(R[i].room,20,R[i].p2,S[k],1.0,0);
      double c127=run(R[i].room,127,R[i].p2,S[k],0.1,0)-run(R[i].room,127,R[i].p2,S[k],1.0,0);
      printf("            %5d   %8.2f       %8.2f          %8.2f\n",S[k],hi-lo,c20,c127);}
    printf("\n");}
  return 0;
}
