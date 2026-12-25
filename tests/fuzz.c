/* Random events and settings, for memory errors:
 *   gcc -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -w -Isrc tests/fuzz.c -o /tmp/fuzz && /tmp/fuzz 0 20 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sim.c"
static uint32_t s; static uint32_t r(uint32_t k){ s=s*1664525u+1013904223u; uint32_t x=s^s>>15; x*=0x85ebca6b; x^=x>>13; return x%k; }
static void par(const char*k,int v){ char b[16]; sprintf(b,"%d",v); P->set_param(0,k,b); }
int main(int c,char**v){ int from=atoi(v[1]),n=atoi(v[2]); (void)c;
 static const char*ks[]={"on","notes","mods","left","right","play","track","prep","empty","empties","loop","drums","grid","page","length","pause","loopkey","made","delete","lights"};
 for(int q=from;q<from+n;q++){ s=(uint32_t)q*7919u+1; sim_reset(); put_(8,0,1); par("notes",1); par("on",1); drums=(int)r(16); par("drums",drums); PRESS=(int)r(5);
  static int dn[32],sd[16],cd[128]; memset(dn,0,sizeof dn);memset(sd,0,sizeof sd);memset(cd,0,sizeof cd);
  int wild=(int)r(3);
  for(int e=0;e<4000;e++){ uint32_t a=r(40);
   if(a<24){int p=(int)r(32);dn[p]^=1;key(dn[p]?0x90:0x80,68+p,dn[p]?1+(int)r(127):0);}
   else if(a<27){int p=(int)r(16);sd[p]^=1;key(sd[p]?0x90:0x80,16+p,sd[p]?127:0);}
   else if(a<30){static const int cs[]={49,58,60,85,88,119,43,42,41,40,14};int k=cs[r(11)];if(k==14)key(0xB0,14,r(2)?1:127);else{cd[k]^=1;key(0xB0,k,cd[k]?127:0);}}
   else if(a<37){const char*k=ks[r(20)];int val=!strcmp(k,"grid")?(int)(wild?r(400):(uint32_t[]){32,64,49,97,128,44,24}[r(7)]):!strcmp(k,"page")||!strcmp(k,"length")?(int)r(4096):!strcmp(k,"track")?(int)r(4):!strcmp(k,"prep")?(int)r(wild?300:16):!strcmp(k,"drums")||!strcmp(k,"empties")?(int)r(16):!strcmp(k,"empty")?(int)r(8):!strcmp(k,"mods")?(int)r(3):(int)r(2);
     if(wild==2&&r(50)==0)val=(int)r(2000000000);par(k,val);}
   else if(a==37)go((int)r(4)); else if(a==38){char b[256];P->get_param(0,"state",b,(int)(r(4)?256:r(256)));if(strlen(b)>255)abort();}
   int w=(int)r(r(10)?8:200);while(w--)frame_step();}
 } printf("ok %d..%d\n",from,from+n); }
