/* Host test for hist_parse, hist_delta, hist_value_at, hist_last (backlog #121
 * step A), with a stubbed transport and real .16 data.  make test-hist (in src/) */
#include "../src/hist.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
static const char * canned, * canned_last;   /* canned_last: the answer to "the newest sample" (no range) */
static char lastq[600];
int stats_http_get(const char*q,char*o,size_t n){(void)q;(void)o;(void)n;return -1;}
int stats_http_get_local(const char*q,char*o,size_t n){(void)q;(void)o;(void)n;return -1;}
int stats_http_get_timeout(const char*q,char*o,size_t n,int l,int t){(void)l;(void)t; snprintf(lastq,sizeof lastq,"%s",q); if(canned_last && !strstr(q,"&from=")) { snprintf(o,n,"HTTP/1.0 200 OK\r\n\r\n%s",canned_last); return 0; } if(!canned) return -1; snprintf(o,n,"HTTP/1.0 200 OK\r\n\r\n%s",canned); return 0;}
static int fails=0;
#define CHECK(c) do{ if(!(c)){printf("FAIL line %d: %s\n",__LINE__,#c);fails++;} }while(0)
int main(void){
  double d=-1,l=-1,v=-1; int r;
  /* today's gas from the real .16 data (imported from .18) */
  /* 1796338800 = 00:00: its reading is the start, so the first hour counts (it was missing until 1.0.47) */
  canned="{ \"1796335200\": 9464700,\"1796338800\": 9465100,\"1796342400\": 9465309,\"1796346000\": 9465459,\"1796349600\": 9465661,\"1796353200\": 9465850,\"1796356800\": 9466045,\"1796360400\": 9466559,\"1796364000\": 9466846,\"1796367600\": 9467123,\"1796371200\": 9467336,\"1796374800\": 9467548,\"1796378400\": 9467724,\"1796382000\": 9467933,\"1796385600\": 9468181,\"1796389200\": 9468245,\"1796392800\": 9468444,\"1796396400\": 9468562,\"1796400000\": null}";
  r=hist_delta("gas_quantity","5yrhours",1796338800,1796399987,&d,&l,0);
  CHECK(r==17); CHECK(d==3462); CHECK(l==9468562);
  CHECK(strstr(lastq,"from=1796335200&to=1796399987")!=NULL);
  /* meter swap: drop is skipped, usage after it counted */
  canned="{ \"1\": 1000,\"2\": 1500,\"3\": 20,\"4\": 120}";
  r=hist_delta("x","h",0,10,&d,&l,0); CHECK(r==4); CHECK(d==600); CHECK(l==120);
  /* after a power cut (1 January 2027): the Toon still had an old reading of the meter, stored for one hour; then the real
   * one came. Gas of the day was 86 m3 instead of 6. */
  canned="{ \"1\": 100000,\"2\": 103000,\"3\": 106000,\"4\": 26000,\"5\": 106200,\"6\": 106300}";
  r=hist_delta("gas_quantity","h",0,10,&d,&l,0); CHECK(r==6); CHECK(d==6300); CHECK(l==106300);
  /* the old reading is the newest one: nothing is known yet of after the cut */
  canned="{ \"1\": 100000,\"2\": 106000,\"3\": 26000}";
  r=hist_delta("gas_quantity","h",0,10,&d,&l,0); CHECK(d==6000);
  /* two cuts, and a little use seen on the old reading */
  canned="{ \"1\": 100000,\"2\": 106000,\"3\": 26000,\"4\": 26010,\"5\": 106100,\"6\": 26000,\"7\": 106500}";
  r=hist_delta("gas_quantity","h",0,10,&d,&l,0); CHECK(d==6500); CHECK(l==106500);
  /* today up to now, as a real morning: the hours, and what the running hour has so far */
  { long now=(long)time(NULL), h=now/3600*3600, m=h-3*3600; static char c[300], e[80];
    snprintf(c,sizeof c,"{ \"%ld\": 50000,\"%ld\": 51500,\"%ld\": 51900,\"%ld\": 52300,\"%ld\": 52600,\"%ld\": null}",m-3600,m,m+3600,m+7200,h,h+3600);
    snprintf(e,sizeof e,"{ \"%ld\": 52715}",h+3600);
    canned=c; canned_last=e;
    r=hist_delta("elec_quantity_lt","5yrhours",m,now,&d,&l,0); CHECK(r==5); CHECK(d==1215); CHECK(l==52715);
    /* just after midnight: only the reading of 00:00 and the running hour: a new day starts at (nearly) 0 */
    snprintf(c,sizeof c,"{ \"%ld\": 51500,\"%ld\": null}",h,h+3600); snprintf(e,sizeof e,"{ \"%ld\": 51504}",h+3600);
    r=hist_delta("elec_quantity_lt","5yrhours",h,now,&d,&l,0); CHECK(r==2); CHECK(d==4); CHECK(l==51504);
    /* a tariff that does not run: the newest sample is an old one, nothing is added */
    snprintf(e,sizeof e,"{ \"%ld\": 51500}",h);
    r=hist_delta("elec_quantity_nt","5yrhours",h,now,&d,&l,0); CHECK(d==0); CHECK(l==51500);
    /* the newest sample cannot be read: the hours still count */
    snprintf(c,sizeof c,"{ \"%ld\": 100,\"%ld\": 250}",m,m+3600); canned_last="{\"result\": \"error\", \"error\": \"x\"}";
    r=hist_delta("elec_quantity_nt","5yrhours",m,now,&d,&l,0); CHECK(r==2); CHECK(d==150);
    canned_last=NULL; }
  /* nothing in period */
  canned="{ \"1\": null,\"2\": NaN}"; d=-7; r=hist_delta("x","h",0,10,&d,&l,0); CHECK(r==0); CHECK(d==-7);
  /* value at midnight */
  canned="{ \"1796335200\": 9461000,\"1796338800\": 9465000}";
  r=hist_value_at("gas_quantity","5yrhours",1796338800,&v,HIST_LOCAL); CHECK(r==1); CHECK(v==9465000);
  r=hist_value_at("gas_quantity","5yrhours",1796338000,&v,HIST_LOCAL); CHECK(r==0);
  canned="{ \"1796335200\": 1,\"1796338800\": null}"; r=hist_value_at("g","h",1796338800,&v,0); CHECK(r==0);
  canned="{\"result\": \"error\", \"error\": \"unknown logger\"}"; r=hist_value_at("g","h",1796338800,&v,0); CHECK(r==HIST_ENOSERIES);
  canned=NULL; r=hist_last("g","h",&v,NULL,0); CHECK(r==HIST_EUNREACH);
  /* last */
  canned="{ \"1796397600\": 1.6}"; long ts=0; r=hist_last("p","30days",&v,&ts,HIST_LOCAL|HIST_QUICK); CHECK(r==0 && v==1.6 && ts==1796397600);
  CHECK(strstr(lastq,"samples=1")!=NULL);
  printf("%s (%d failures)\n", fails?"FAILED":"all ok", fails); return fails!=0;
}
