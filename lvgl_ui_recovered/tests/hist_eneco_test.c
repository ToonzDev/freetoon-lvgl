/* Host test for hist_eneco.c / hist.c (backlog #121 step A): request format,
 * batching, errors, hist_newest, with a stubbed transport.  make test-hist (in src/) */
#include "../src/hist.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
static const char * canned = "{\"result\":\"ok\"}";
static int calls; static char q1[20000]; static int lastlocal, lastto;
int stats_http_get(const char*q,char*o,size_t n){(void)q;(void)o;(void)n;return -1;}
int stats_http_get_local(const char*q,char*o,size_t n){(void)q;(void)o;(void)n;return -1;}
int stats_http_get_timeout(const char*q,char*o,size_t n,int l,int t){ if(!calls) snprintf(q1,sizeof q1,"%s",q); calls++; lastlocal=l; lastto=t; snprintf(o,n,"HTTP/1.0 200 OK\r\n\r\n%s",canned); return 0;}
static int fails=0;
#define CHECK(c) do{ if(!(c)){printf("FAIL line %d: %s\n",__LINE__,#c);fails++;} }while(0)
int main(void){
  hist_pt_t p[3]={{1640412000,3528851},{1640415600,NAN},{1640419200,3528900.5}};
  int r=hist_write("gas_quantity","5yrhours",p,3);
  CHECK(r==2); CHECK(calls==1); CHECK(lastlocal==1); CHECK(lastto==3);
  CHECK(!strcmp(q1,"hcb_rrd?action=setRrdData&loggerName=gas_quantity&rra=5yrhours&samples=%7B%221640412000%22%3A3528851.000%2C%221640419200%22%3A3528900.500%7D"));
  if(fails) printf("  got %s\n",q1);
  /* batching: 1000 samples -> 3 calls */
  hist_pt_t *b=malloc(sizeof *b*1000); for(int i=0;i<1000;i++){b[i].ts=1000+i*3600;b[i].v=i;}
  calls=0; r=hist_write("x","5yrhours",b,1000); CHECK(r==1000); CHECK(calls==3); free(b);
  /* all NaN -> nothing sent */
  hist_pt_t nn[2]={{1,NAN},{2,NAN}}; calls=0; r=hist_write("x","h",nn,2); CHECK(r==0); CHECK(calls==0);
  /* errors */
  canned="{\"result\": \"error\", \"error\": \"unknown logger\"}"; calls=0;
  r=hist_write("nosuch","5min",p,1); CHECK(r==HIST_ENOSERIES);
  canned="{\"result\": \"error\", \"error\": \"trying to write 1 which is after RRA range\"}";
  r=hist_write("x","5min",p,1); CHECK(r==HIST_EERROR);
  r=hist_write("x","5min",p,1); CHECK(r==HIST_EERROR);   /* logged once */
  canned="{\"result\":\"ok\"}"; CHECK(hist_put("x","5min",100,1.5)==0); CHECK(hist_put("x","5min",100,NAN)==-1);
  /* uuid form */
  calls=0; hist_put("@abc-123","1monthhour",7200,42); CHECK(strstr(q1,"&logger=abc-123&rra=1monthhour")!=NULL);
  /* newest */
  canned="{ \"1\": 5,\"2\": 6,\"3\": null}"; double v; long ts;
  CHECK(hist_newest("x","h",1,3,&v,&ts,0)==1 && v==6 && ts==2);
  canned="{ \"1\": null}"; CHECK(hist_newest("x","h",1,3,&v,&ts,0)==0);
  canned="{\"result\": \"error\", \"error\": \"unknown logger\"}"; CHECK(hist_newest("x","h",1,3,&v,&ts,0)==HIST_ENOSERIES);
  /* slow flag */
  canned="{ \"1\": 1}"; hist_pt_t o[2]; hist_read("x","h",1,2,2,o,HIST_LOCAL|HIST_SLOW); CHECK(lastto==60 && lastlocal==1);
  printf("%s (%d failures)\n", fails?"FAILED":"all ok", fails); return fails!=0;
}
