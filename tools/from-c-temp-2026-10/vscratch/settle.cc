#include "../../temp/GitHub/fm1-laboratory/dsp/engine/fm1_drone.h"
#include <stdio.h>
#include <math.h>
using namespace fm1;
#define SR 44100
static fx_rack_t r;
static double wet(uint8_t room,uint8_t decay,uint8_t p2,double fill,double meas){
    int32_t in_l[FM1_FX_CHANS],in_r[FM1_FX_CHANS]; double sq=0;
    long nf=(long)(fill*SR),nm=(long)(meas*SR);
    fx_rack_init(&r); fx_chan_set_type(&r.ch[0],FX_VERB);
    fx_chan_set_slot_q8(&r.ch[0],1,(int32_t)room<<8);
    fx_chan_set_slot_q8(&r.ch[0],2,(int32_t)decay<<8);
    fx_chan_set_slot_q8(&r.ch[0],3,(int32_t)p2<<8);
    fx_chan_set_dest(&r.ch[0],DEST_OUT);
    for(uint32_t k=0;k<FM1_FX_CHANS;k++) in_l[k]=in_r[k]=0;
    for(long i=0;i<nf+nm;i++){int32_t ol=0,orr=0;uint8_t act[FM1_FX_CHANS];uint32_t na;
        int32_t s=(int32_t)(32000.0*sin(2.0*M_PI*220.0*(double)i/SR));
        in_l[0]+=s; in_r[0]+=s;
        na=fx_rack_active(&r,act);
        fx_rack_sample(&r,r.cursor,act,na,in_l,in_r,&ol,&orr);
        r.cursor=(r.cursor+1u)&FM1_FX_LMASK;
        if(i>=nf) sq+=(double)ol*(double)ol;}
    return 20.0*log10(sqrt(sq/(double)nm)/(32000.0/1.4142)+1e-9);
}
int main(){
  static const struct{const char*n;uint8_t room,p2;}R[]={{"ROOM   ",10,40},{"PLATE  ",45,40},{"HALL   ",75,40},{"SHIMMER",110,0}};
  static const uint8_t D[]={20,40,60,80,100,127};
  static const double F[]={1.0,4.0,12.0,40.0};
  for(int f=0;f<4;f++){
    printf("\nsettle %4.0f s, measure 2 s  DECAY",F[f]);
    for(int j=0;j<6;j++) printf(" %6d",D[j]); printf("   swing\n");
    for(int i=0;i<4;i++){ double lo=1e9,hi=-1e9; printf("  %s                 ",R[i].n);
      for(int j=0;j<6;j++){double v=wet(R[i].room,D[j],R[i].p2,F[f],2.0);
        if(v<lo)lo=v; if(v>hi)hi=v; printf(" %6.1f",v);} printf("   %5.1f\n",hi-lo);} }
  return 0;
}
