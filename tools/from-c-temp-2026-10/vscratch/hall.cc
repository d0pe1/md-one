#include "../../temp/GitHub/fm1-laboratory/dsp/engine/fm1_drone.h"
#include <stdio.h>
#include <math.h>
using namespace fm1;
#define SR 44100
static fx_rack_t r;
static void setup(uint8_t room,uint8_t decay,uint8_t p2){
    fx_rack_init(&r); fx_chan_set_type(&r.ch[0],FX_VERB);
    fx_chan_set_slot_q8(&r.ch[0],1,(int32_t)room<<8);
    fx_chan_set_slot_q8(&r.ch[0],2,(int32_t)decay<<8);
    fx_chan_set_slot_q8(&r.ch[0],3,(int32_t)p2<<8);
    fx_chan_set_dest(&r.ch[0],DEST_OUT);
}
/* wet level, dB relative to the dry, at input amplitude `amp` */
static double wet(uint8_t room,uint8_t decay,uint8_t p2,double amp,double hz){
    int32_t in_l[FM1_FX_CHANS],in_r[FM1_FX_CHANS]; double sq=0; long n=SR*4;
    setup(room,decay,p2);
    for(uint32_t k=0;k<FM1_FX_CHANS;k++) in_l[k]=in_r[k]=0;
    for(long i=0;i<n;i++){int32_t ol=0,orr=0;uint8_t act[FM1_FX_CHANS];uint32_t na;
        int32_t s=(int32_t)(32000.0*amp*sin(2.0*M_PI*hz*(double)i/SR));
        in_l[0]+=s; in_r[0]+=s;
        na=fx_rack_active(&r,act);
        fx_rack_sample(&r,r.cursor,act,na,in_l,in_r,&ol,&orr);
        r.cursor=(r.cursor+1u)&FM1_FX_LMASK;
        if(i>=SR*2) sq+=(double)ol*(double)ol;}
    return 20.0*log10(sqrt(sq/(double)(SR*2))/(32000.0*amp/1.4142)+1e-9);
}
/* T60-ish: seconds for the burst tail to fall 40 dB */
static double t40(uint8_t room,uint8_t decay,uint8_t p2){
    int32_t in_l[FM1_FX_CHANS],in_r[FM1_FX_CHANS];
    long n=SR*25, burst=SR/2; double pk=0; long fall=-1;
    setup(room,decay,p2);
    for(uint32_t k=0;k<FM1_FX_CHANS;k++) in_l[k]=in_r[k]=0;
    double env=0;
    for(long i=0;i<n;i++){int32_t ol=0,orr=0;uint8_t act[FM1_FX_CHANS];uint32_t na;
        int32_t s=(i<burst)?(int32_t)(26000.0*sin(2.0*M_PI*220.0*(double)i/SR)):0;
        in_l[0]+=s; in_r[0]+=s;
        na=fx_rack_active(&r,act);
        fx_rack_sample(&r,r.cursor,act,na,in_l,in_r,&ol,&orr);
        r.cursor=(r.cursor+1u)&FM1_FX_LMASK;
        double a=fabs((double)ol); env+=(a-env)*0.0005;
        if(i==burst){pk=env;}
        if(i>burst&&fall<0&&pk>0&&env<pk*0.01) fall=i-burst;}
    return fall<0?-1.0:(double)fall/SR;
}
int main(){
  static const struct{const char*n;uint8_t room,p2;}R[]={{"ROOM   ",10,40},{"PLATE  ",45,40},{"HALL   ",75,40},{"SHIMMER",110,0}};
  printf("Level dependence: wet dB vs dry at three input amplitudes (DSTR=0)\n");
  printf("                  DECAY 20                     DECAY 127\n");
  printf("              1.0    0.1   0.01          1.0    0.1   0.01\n");
  for(int i=0;i<4;i++)
    printf("  %s  %6.1f %6.1f %6.1f       %6.1f %6.1f %6.1f\n",R[i].n,
      wet(R[i].room,20,R[i].p2,1.0,220.0),wet(R[i].room,20,R[i].p2,0.1,220.0),wet(R[i].room,20,R[i].p2,0.01,220.0),
      wet(R[i].room,127,R[i].p2,1.0,220.0),wet(R[i].room,127,R[i].p2,0.1,220.0),wet(R[i].room,127,R[i].p2,0.01,220.0));
  printf("\nFrequency dependence of the DECAY 20 -> 127 swing, dB (amp 0.1)\n");
  printf("              110Hz  220Hz  440Hz  880Hz 1760Hz\n");
  static const double F[]={110,220,440,880,1760};
  for(int i=0;i<4;i++){printf("  %s",R[i].n);
    for(int f=0;f<5;f++) printf(" %6.1f",wet(R[i].room,127,R[i].p2,0.1,F[f])-wet(R[i].room,20,R[i].p2,0.1,F[f]));
    printf("\n");}
  printf("\nTail: seconds to fall 40 dB after a 0.5 s burst, DAMP as above\n");
  printf("              DECAY 20   DECAY 100  DECAY 127\n");
  for(int i=0;i<4;i++)
    printf("  %s  %8.2f %10.2f %10.2f\n",R[i].n,
      t40(R[i].room,20,R[i].p2),t40(R[i].room,100,R[i].p2),t40(R[i].room,127,R[i].p2));
  return 0;
}
