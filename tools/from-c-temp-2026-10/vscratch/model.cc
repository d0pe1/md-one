#include "../../temp/GitHub/fm1-laboratory/dsp/engine/fm1_drone.h"
#include <stdio.h>
#include <math.h>
using namespace fm1;
#define SR 44100
static fx_rack_t r;
static double saw(double f0,long i){double s=0;int nmax=(int)(9000.0/f0);
    for(int n=1;n<=nmax;n++) s+=sin(2.0*M_PI*n*f0*(double)i/SR)/n; return s;}
static double wet(uint8_t room,uint8_t decay){
    int32_t in_l[FM1_FX_CHANS],in_r[FM1_FX_CHANS]; double sq=0,dsq=0; long n=SR*6;
    fx_rack_init(&r); fx_chan_set_type(&r.ch[0],FX_VERB);
    fx_chan_set_slot_q8(&r.ch[0],1,(int32_t)room<<8);
    fx_chan_set_slot_q8(&r.ch[0],2,(int32_t)decay<<8);
    fx_chan_set_slot_q8(&r.ch[0],3,0);            /* DAMP 0: the LP is a wire */
    fx_chan_set_dest(&r.ch[0],DEST_OUT);
    for(uint32_t k=0;k<FM1_FX_CHANS;k++) in_l[k]=in_r[k]=0;
    for(long i=0;i<n;i++){int32_t ol=0,orr=0;uint8_t act[FM1_FX_CHANS];uint32_t na;
        int32_t s=(int32_t)(4000.0*saw(107.666,i));   /* 18 dB down: no clipping */
        in_l[0]+=s; in_r[0]+=s;
        na=fx_rack_active(&r,act);
        fx_rack_sample(&r,r.cursor,act,na,in_l,in_r,&ol,&orr);
        r.cursor=(r.cursor+1u)&FM1_FX_LMASK;
        if(i>=SR*4){sq+=(double)ol*(double)ol; dsq+=(double)s*(double)s;}}
    return 20.0*log10(sqrt(sq/dsq)+1e-9);
}
static double krt(int p){int d=127-p; return (4096.0-82.0-(double)((2662*d*d)/(127*127)))/4096.0;}
int main(){
  static const struct{const char*n;uint8_t room;}R[]={{"ROOM   ",10},{"PLATE  ",45},{"HALL   ",75}};
  static const int D[]={0,20,40,60,80,100,115,127};
  printf("SETTLED WET LEVEL vs the two models. DAMP 0, no compensation,\n");
  printf("input 18 dB down so nothing saturates, broadband saw, 2 s after 4 s fill.\n");
  printf("All three curves are referenced to their own value at DECAY 100.\n\n");
  printf("  DECAY   krt    1/sqrt(1-krt^2)  1/sqrt(1-krt^4)");
  for(int i=0;i<3;i++) printf("  %s",R[i].n); printf("\n");
  double m2[8],m4[8],me[3][8];
  for(int j=0;j<8;j++){double k=krt(D[j]);
    m2[j]=20*log10(1.0/sqrt(1-k*k)); m4[j]=20*log10(1.0/sqrt(1-k*k*k*k));
    for(int i=0;i<3;i++) me[i][j]=wet(R[i].room,(uint8_t)D[j]);}
  int ref=5;  /* DECAY 100 */
  for(int j=0;j<8;j++){
    printf("  %4d  %5.3f      %7.2f          %7.2f   ",D[j],krt(D[j]),m2[j]-m2[ref],m4[j]-m4[ref]);
    for(int i=0;i<3;i++) printf("  %7.2f",me[i][j]-me[i][ref]);
    printf("\n");}
  printf("\n  rms error of each model against each room, dB:\n");
  for(int i=0;i<3;i++){double e2=0,e4=0;
    for(int j=0;j<8;j++){double d2=(me[i][j]-me[i][ref])-(m2[j]-m2[ref]);
                         double d4=(me[i][j]-me[i][ref])-(m4[j]-m4[ref]);
                         e2+=d2*d2; e4+=d4*d4;}
    printf("    %s   krt^2 model %5.2f    krt^4 model %5.2f\n",R[i].n,sqrt(e2/8),sqrt(e4/8));}
  return 0;
}
