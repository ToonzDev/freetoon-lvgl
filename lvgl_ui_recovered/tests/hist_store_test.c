/* Host test for hist_store.c (backlog #121 step B): bins, consolidation,
 * reopen, ring wrap, gaps, thinning, import, plus timings.  make test-hist (in src/) */
#include "../src/hist_store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
static int fails=0;
#define CHECK(c) do{ if(!(c)){printf("FAIL line %d: %s\n",__LINE__,#c);fails++;} }while(0)
#define H 3600L
static double now_s(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
int main(void){
  const char *P="/tmp/hstest.fth"; unlink(P); unlink("/tmp/hstest.fth.old");
  hs_arch_def_t gas[2]={{"5yrhours",3600,43830,HS_LAST},{"10yrdays",86400,3653,HS_LAST}};
  hs_t *s=hs_open(P,0,gas,2); CHECK(s!=NULL);
  long T0=1796342400; /* an hour boundary (bin end) */
  /* bin end semantics: at T0 -> bin T0; T0+900 -> bin T0+H */
  hs_add(s,T0,9465309); hs_add(s,T0+900,9465400); hs_add(s,T0+1800,9465459);
  hist_pt_t o[600]; int n;
  /* as hcb_rrd: bins starting at or after `from`; a ranged read shows the open bin empty */
  n=hs_read(s,"5yrhours",T0-60,T0+1800,10,o); CHECK(n==1 && o[0].ts==T0+H && isnan(o[0].v));
  n=hs_read(s,"5yrhours",T0-H,T0+1800,10,o); CHECK(n==2);
  CHECK(o[0].ts==T0 && o[0].v==9465309); CHECK(o[1].ts==T0+H && isnan(o[1].v));
  n=hs_read(s,"5yrhours",0,0,1,o); CHECK(n==1 && o[0].ts==T0+H && o[0].v==9465459);   /* hist_last: open bin's value */
  hs_add(s,T0+H+5,9465500);               /* closes bin T0+H */
  CHECK(hs_flush(s)==0);
  hs_close(s);
  s=hs_open(P,0,gas,2); CHECK(s!=NULL);
  n=hs_read(s,"5yrhours",T0-H,T0+2*H,10,o); CHECK(n==3);
  CHECK(o[0].v==9465309 && o[1].v==9465459 && o[2].ts==T0+2*H && o[2].v==9465500);
  n=hs_read(s,"10yrdays",T0-86400,T0+86400,10,o); CHECK(n==2 && o[0].ts==T0 && o[0].v==9465309 && o[1].v==9465500);
  CHECK(hs_read(s,"nosuch",0,0,10,o)==HIST_ENOSERIES);
  /* gap: next sample 3 hours later -> two empty bins */
  hs_add(s,T0+5*H,9466000); hs_add(s,T0+6*H,9466100); hs_flush(s);
  n=hs_read(s,"5yrhours",T0+H,T0+6*H,10,o); CHECK(n==5);
  CHECK(o[0].v==9465500 && isnan(o[1].v) && isnan(o[2].v) && o[3].v==9466000 && isnan(o[4].v));   /* T0+6H still open */
  hs_close(s);
  /* layout change -> old file kept aside */
  hs_arch_def_t gas2[1]={{"5yrhours",3600,100,HS_LAST}};
  s=hs_open(P,0,gas2,1); CHECK(s!=NULL); CHECK(access("/tmp/hstest.fth.old",F_OK)==0);
  n=hs_read(s,"5yrhours",0,0,10,o); CHECK(n==0); hs_close(s);

  /* ring wrap and thinning, average, scale 2 */
  const char *Q="/tmp/hstest2.fth"; unlink(Q);
  hs_arch_def_t fl[1]={{"5min",300,5,HS_AVG}};
  s=hs_open(Q,2,fl,1);
  long B=1796397600;
  for(int k=0;k<8;k++){ hs_add(s,B+k*300-200,1.0+k); hs_add(s,B+k*300-100,2.0+k); }   /* bins B..B+7*300, avg 1.5+k */
  hs_flush(s);
  n=hs_read(s,"5min",0,0,100,o); CHECK(n==5);
  CHECK(o[0].ts==B+3*300 && fabs(o[0].v-4.5)<1e-9 && fabs(o[4].v-8.5)<1e-9);
  n=hs_read(s,"5min",B-3600,B+3*300,100,o); CHECK(n==1 && fabs(o[0].v-4.5)<1e-9);   /* older dropped out */
  hs_add(s,B+20*300,-1.234); hs_add(s,B+20*300-10,-1.236);   /* avg -1.235 -> stored -124 (round half away) */
  n=hs_read(s,"5min",0,0,100,o); CHECK(o[n-1].ts==B+20*300 && fabs(o[n-1].v+1.24)<1e-9);
  hs_close(s);

  /* thinning: 24 hourly LAST into 6 groups of 4 */
  const char *R="/tmp/hstest3.fth"; unlink(R);
  hs_arch_def_t hr[1]={{"h",3600,100,HS_LAST}};
  s=hs_open(R,0,hr,1);
  for(int k=1;k<=24;k++) hs_put(s,"h",T0+k*H,k*10);
  hs_flush(s);
  /* bins T0+2H..T0+24H (23): every 3rd ending at T0+24H, 7 points, the first 6 returned */
  n=hs_read(s,"h",T0+H,T0+24*H,6,o); CHECK(n==6);
  CHECK(o[0].ts==T0+6*H && o[0].v==60 && o[5].ts==T0+21*H && o[5].v==210);
  n=hs_read(s,"h",T0+H,T0+24*H,5,o); CHECK(n==5 && o[0].ts==T0+4*H && o[4].v==200);   /* every 4th */
  n=hs_read(s,"h",T0+H,T0+24*H,30,o); CHECK(n==23 && o[22].v==240);
  /* put into the past of an existing store, and over the open bin */
  hs_add(s,T0+25*H,250);
  CHECK(hs_put(s,"h",T0+3*H,33)==0); CHECK(hs_put(s,"h",T0+25*H-10,251)==0); hs_flush(s);
  n=hs_read(s,"h",T0+2*H,T0+3*H,3,o); CHECK(n==1 && o[0].v==33);
  n=hs_read(s,"h",0,0,1,o); CHECK(n==1 && o[0].ts==T0+25*H && o[0].v==251);
  /* the same bin twice with another in between: the later value wins */
  hs_put(s,"h",T0+10*H,1); hs_put(s,"h",T0+11*H,2); hs_put(s,"h",T0+10*H,3);
  n=hs_read(s,"h",T0+9*H,T0+10*H,3,o); CHECK(n==1 && o[0].v==3);   /* before flush */
  hs_flush(s);
  n=hs_read(s,"h",T0+9*H,T0+11*H,3,o); CHECK(n==2 && o[0].v==3 && o[1].v==2);   /* after */
  hs_close(s);

  /* a 5-year hourly import: size and speed */
  const char *S5="/tmp/hstest5.fth"; unlink(S5);
  double t0=now_s();
  s=hs_open(S5,0,gas,2);
  long start=T0-43830L*H;
  for(long k=0;k<43830;k++){ hs_put(s,"5yrhours",start+k*H,1000000+k*7); if(k%24==0) hs_put(s,"10yrdays",start+k*H,1000000+k*7); }
  unsigned long long wb0,ww0,ws0,wb1,ww1,ws1; hs_stats(&wb0,&ww0,&ws0);
  hs_flush(s);
  hs_stats(&wb1,&ww1,&ws1);
  /* consecutive bins in one write per run (the ring wraps once per archive): 43830+3653 bins, a handful of writes */
  CHECK(ww1-ww0 <= 200 && wb1-wb0 >= (43830ULL+1827)*4);
  hs_close(s);
  double t1=now_s();
  s=hs_open(S5,0,gas,2);
  n=hs_read(s,"5yrhours",0,0,512,o);
  double t2=now_s();
  /* every 85th hour ending at the newest, 513 points of which the first 512 */
  CHECK(n==512 && o[511].ts==T0-86*H && o[511].v==1000000+(43829-85)*7);
  n=hs_read(s,"5yrhours",T0-48*H,T0,64,o); CHECK(n==47 && o[46].ts==T0-H && o[46].v==1000000+43829*7);
  hs_close(s);
  struct stat st; stat(S5,&st);
  printf("5-year import: %.0f KB, write %.3f s, read+thin %.4f s\n", st.st_size/1024.0, t1-t0, t2-t1);
  /* a day of live feeding: 15 series, a sample a minute, flush every 10 min */
  {
    hs_arch_def_t cnt[2]={{"5yrhours",3600,43830,HS_LAST},{"10yrdays",86400,3653,HS_LAST}};
    hs_arch_def_t flw[1]={{"5min",300,8928,HS_AVG}};
    hs_arch_def_t thr[2]={{"30days",60,43200,HS_LAST},{"year",3600,8765,HS_AVG}};
    hs_t *ss[15]; char p[64];
    for(int k=0;k<15;k++){ snprintf(p,sizeof p,"/tmp/hslive%d.fth",k); unlink(p);
      ss[k]= k<7 ? hs_open(p,0,cnt,2) : k<12 ? hs_open(p,0,flw,1) : hs_open(p,2,thr,2); }
    double a0=now_s();
    long L0=T0;
    for(int m=0;m<1440;m++){
      for(int k=0;k<15;k++) hs_add(ss[k],L0+m*60+30, k<7 ? 1000000.0+m*3 : k<12 ? 300.0+(m%17) : 1.5+(m%7)*0.01);
      if(m%10==9) for(int k=0;k<15;k++) hs_flush(ss[k]);
    }
    double a1=now_s();
    for(int k=0;k<15;k++){ snprintf(p,sizeof p,"/tmp/hslive%d.fth",k); hs_close(ss[k]); unlink(p); }
    printf("one day live, 15 series: %.3f s CPU (%.3f ms per minute)\n", a1-a0, (a1-a0)*1000/1440);
  }
  printf("%s (%d failures)\n", fails?"FAILED":"all ok", fails); return fails!=0;
}
