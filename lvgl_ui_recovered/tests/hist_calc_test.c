/* Host test for hist_parse, hist_delta, hist_value_at, hist_last (backlog #121
 * step A), with a stubbed transport and real .16 data.  make test-hist (in src/) */
#include "../src/hist.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
static const char * canned;
static char lastq[600];
int stats_http_get(const char*q,char*o,size_t n){(void)q;(void)o;(void)n;return -1;}
int stats_http_get_local(const char*q,char*o,size_t n){(void)q;(void)o;(void)n;return -1;}
int stats_http_get_timeout(const char*q,char*o,size_t n,int l,int t){(void)l;(void)t; snprintf(lastq,sizeof lastq,"%s",q); if(!canned) return -1; snprintf(o,n,"HTTP/1.0 200 OK\r\n\r\n%s",canned); return 0;}
static int fails=0;
#define CHECK(c) do{ if(!(c)){printf("FAIL line %d: %s\n",__LINE__,#c);fails++;} }while(0)
int main(void){
  double d=-1,l=-1,v=-1; int r;
  /* today's gas from the real .16 data (imported from .18) */
  canned="{ \"1796342400\": 9465309,\"1796346000\": 9465459,\"1796349600\": 9465661,\"1796353200\": 9465850,\"1796356800\": 9466045,\"1796360400\": 9466559,\"1796364000\": 9466846,\"1796367600\": 9467123,\"1796371200\": 9467336,\"1796374800\": 9467548,\"1796378400\": 9467724,\"1796382000\": 9467933,\"1796385600\": 9468181,\"1796389200\": 9468245,\"1796392800\": 9468444,\"1796396400\": 9468562,\"1796400000\": null}";
  r=hist_delta("gas_quantity","5yrhours",1796338800,1796399987,&d,&l,0);
  CHECK(r==16); CHECK(d==3253); CHECK(l==9468562);
  CHECK(strstr(lastq,"from=1796338800&to=1796399987")!=NULL);
  /* meter swap: drop is skipped, usage after it counted */
  canned="{ \"1\": 1000,\"2\": 1500,\"3\": 20,\"4\": 120}";
  r=hist_delta("x","h",0,10,&d,&l,0); CHECK(r==4); CHECK(d==600); CHECK(l==120);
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
