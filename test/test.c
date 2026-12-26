#include <fcntl.h>
#include <sys/mman.h>
#include "../engine/include/doom_engine.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
/* Script: at frame N do something. Virtual clock: exact and repeatable. */
static int64_t clock_us; static volatile bool stop; static uint32_t frame_no; static int verbose;
struct step { uint32_t frame; char what; int a, b; };  /* D key down, U key up, M mouse dx,buttons, W wheel, P picture, S stop */
static const struct step *script; static int pos;
static char tag[32]; static uint8_t last[64000]; static uint16_t lastpal[256]; static bool audio; static double audio_energy; static uint32_t audio_blocks; static int peak_sample;
static double render_time, audio_time; static size_t live_blocks;
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec*1e-9;}
static void *al(size_t n){live_blocks++;return malloc(n);} static void rel(void*p){live_blocks--;free(p);}
static int64_t tim(void){return clock_us;} static void slp(uint32_t ms){clock_us+=ms*1000;}
static void lg(void*c,const char*l){(void)c;if(verbose)printf("    | %s\n",l);}
static void pic(const char*n){char p[96];snprintf(p,96,"/home/claude/doom/out/%s.ppm",n);FILE*f=fopen(p,"wb");fprintf(f,"P6\n320 200\n255\n");for(int i=0;i<64000;i++){uint16_t c=lastpal[last[i]];uint8_t r[3]={(c>>11)*255/31,((c>>5)&63)*255/63,(c&31)*255/31};fwrite(r,3,1,f);}fclose(f);}
static void fr(void*c,const uint8_t*p,const uint16_t*pal){(void)c;memcpy(last,p,64000);memcpy(lastpal,pal,512);frame_no++;clock_us+=1000;
 if(audio){static int16_t b[2*631];double t=now();doom_engine_audio(b,630);audio_time+=now()-t;audio_blocks++;for(int i=0;i<1260;i++){audio_energy+=(double)b[i]*b[i];if(abs(b[i])>peak_sample)peak_sample=abs(b[i]);}}}
static bool ev(void*c,struct doom_event*e){(void)c;while(script[pos].what&&script[pos].frame<=frame_no){const struct step*s=&script[pos++];memset(e,0,sizeof*e);char n[64];switch(s->what){case'D':e->type=DOOM_EVENT_KEY_DOWN;e->key=s->a;return true;case'U':e->type=DOOM_EVENT_KEY_UP;e->key=s->a;return true;case'M':e->type=DOOM_EVENT_MOUSE;e->dx=s->a;e->buttons=s->b;return true;case'W':e->type=DOOM_EVENT_MOUSE;e->wheel=s->a;return true;case'P':snprintf(n,64,"%s_%d",tag,s->a);pic(n);break;case'S':stop=true;break;}}return false;}
static void as(void*c){(void)c;audio=true;} static void ae(void*c){(void)c;audio=false;}
static size_t limit=6<<20;
/* Spel in het geheugen (alleen-lezen, zoals flash) en opslag bij de host */
static const void*mem_wad;static size_t mem_size;static bool host_files;static struct{char name[32];char*data;size_t size;}store[16];
static int lf(void*c,const char*n,void*b,size_t z){(void)c;for(int i=0;i<16;i++)if(store[i].data&&!strcmp(store[i].name,n)){memcpy(b,store[i].data,z<store[i].size?z:store[i].size);return store[i].size;}return -1;}
static bool sf(void*c,const char*n,const void*d,size_t z){(void)c;int k=-1;for(int i=15;i>=0;i--)if(!store[i].data||!strcmp(store[i].name,n))k=i;for(int i=0;i<16;i++)if(store[i].data&&!strcmp(store[i].name,n))k=i;free(store[k].data);strcpy(store[k].name,n);store[k].data=malloc(z);memcpy(store[k].data,d,z);store[k].size=z;return true;}

static bool play(const char*t,const char*wad,const struct step*s,struct doom_result*r){strcpy(tag,t);script=s;pos=0;frame_no=0;stop=false;struct doom_host h={.wad=wad,.wad_data=mem_wad,.wad_size=mem_size,.load_file=host_files?lf:NULL,.store_file=host_files?sf:NULL,.save_directory="/home/claude/doom/save",.memory_limit=limit,.smooth=getenv("SMOOTH")!=NULL,.alloc_fast=getenv("FAST")!=NULL?al:NULL,.stop=&stop,.alloc=al,.release=rel,.time_us=tim,.sleep_ms=slp,.log=lg,.frame=fr,.poll_event=ev,.audio_start=as,.audio_stop=ae};double a=now();bool ok=doom_engine_run(&h,r);render_time=now()-a;return ok;}
#define TAP(f,k) {f,'D',k,0},{f+2,'U',k,0}
#define ENTER 0x28
#define ESC 0x29
#define DOWN 0x51
#define STARTGAME TAP(20,ESC),TAP(30,ENTER),TAP(40,ENTER),TAP(50,ENTER)
static const struct step title[]={{30,'P',0,0},TAP(40,ESC),{60,'P',1,0},{70,'S',0,0},{0}};
static const struct step level[]={STARTGAME,{140,'P',0,0},{150,'D',0x1A,0},{170,'U',0x1A,0},{171,'P',1,0},{172,'M',250,0},{180,'P',2,0},{190,'M',0,1},{194,'P',3,0},{230,'M',0,0},{235,'W',-1,0},{270,'P',4,0},{280,'D',0x07,0},{290,'U',0x07,0},TAP(300,0x2B),{310,'P',5,0},TAP(312,0x2B),
 TAP(330,0x3B),TAP(340,ENTER),TAP(350,0x04),TAP(355,ENTER),{370,'P',6,0},{380,'S',0,0},{0}};  /* F2 = save */
static const struct step load[]={TAP(20,0x3C),TAP(30,ENTER),{90,'P',0,0},{100,'S',0,0},{0}};    /* F3 = load */
static const struct step quit[]={STARTGAME,TAP(100,0x43),TAP(110,0x1C),{400,'S',0,0},{0}};        /* F10, y */
static const struct step demo[]={{3000,'S',0,0},{0}};
static const struct step cheat[]={STARTGAME,TAP(100,0x0C),TAP(104,0x07),TAP(108,0x09),TAP(112,0x04),{130,'W',1,0},{170,'P',0,0},{171,'W',1,0},{210,'P',1,0},{211,'W',1,0},{250,'P',2,0},{260,'S',0,0},{0}};  /* idfa */
int fails;
/* Kapotte SD-kaart: lezen faalt vanaf de n-de keer, of schrijven zegt goed maar bewaart niets */
static long read_left=-1; static bool drop_writes;
size_t __real_fread(void*,size_t,size_t,FILE*); size_t __real_fwrite(const void*,size_t,size_t,FILE*);
size_t __wrap_fread(void*p,size_t s,size_t n,FILE*f){if(read_left==0)return 0;if(read_left>0)read_left--;return __real_fread(p,s,n,f);}
size_t __wrap_fwrite(const void*p,size_t s,size_t n,FILE*f){if(!drop_writes)return __real_fwrite(p,s,n,f);char*z=calloc(s,n);__real_fwrite(z,s,n,f);free(z);return n;}
#define CHECK(x) do{if(!(x)){printf("FOUT regel %d: %s\n",__LINE__,#x);fails++;}}while(0)
int main(int c,char**v){(void)c;const char*wad=v[1];verbose=getenv("V")!=NULL;struct doom_result r;mkdir("/home/claude/doom/save",0755);mkdir("/home/claude/doom/out",0755);
 CHECK(play("title",wad,title,&r));printf("titel: piek %zu KB, beelden %u, opgeruimd %u, '%s'\n",r.peak_memory/1024,r.frames,r.leaked_blocks,r.message);size_t base_blocks=live_blocks;
 CHECK(play("level",wad,level,&r));printf("level: piek %zu KB, beelden %u '%s' geluid %.0f max %d\n",r.peak_memory/1024,r.frames,r.message,audio_energy/audio_blocks/1260,peak_sample);
 CHECK(play("load",wad,load,&r));printf("laden: piek %zu KB '%s'\n",r.peak_memory/1024,r.message);
 CHECK(play("cheat",wad,cheat,&r));
 CHECK(play("quit",wad,quit,&r));printf("afsluiten via menu: beelden %u\n",r.frames);CHECK(r.frames<300);
 CHECK(!play("weg","/tmp/bestaatniet.wad",title,&r));printf("ontbrekende WAD: '%s'\n",r.message);
 FILE*f=fopen("/tmp/fout.wad","wb");fwrite("rommel rommel",13,1,f);fclose(f);CHECK(!play("fout","/tmp/fout.wad",title,&r));printf("foute WAD: '%s'\n",r.message);
 int schoon=0;for(long k=0;k<3000;k+=k<60?1:37){read_left=k;bool ok=play("leesfout",wad,level,&r);if(!ok){schoon++;CHECK(r.message[0]);}CHECK(live_blocks==base_blocks);}read_left=-1;printf("leesfouten: %d keer netjes gestopt\n",schoon);CHECK(schoon>60);
 {char q[2][99];struct stat v0,v1;(void)q;CHECK(play("level",wad,level,&r));system("cd /home/claude/doom/save; md5sum *.dsg > /tmp/voor.md5");drop_writes=true;CHECK(play("level",wad,level,&r));drop_writes=false;CHECK(system("cd /home/claude/doom/save; md5sum -c --quiet /tmp/voor.md5 && ! ls *.new 2>/dev/null")==0);printf("kaart die niets bewaart: oude opslag nog heel\n");(void)v0;(void)v1;}
 {int fd=open(wad,O_RDONLY);struct stat v;fstat(fd,&v);mem_size=v.st_size;mem_wad=mmap(NULL,mem_size,PROT_READ,MAP_PRIVATE,fd,0);host_files=true;
  CHECK(play("mem",wad,title,&r));printf("uit geheugen: piek %zu KB '%s'\n",r.peak_memory/1024,r.message);CHECK(play("memlevel",wad,level,&r));printf("level uit geheugen: piek %zu KB '%s'\n",r.peak_memory/1024,r.message);CHECK(play("memload",wad,load,&r));CHECK(play("memcheat",wad,cheat,&r));CHECK(play("memdemo",wad,demo,&r));
  for(int i=0;i<16;i++)if(store[i].data)printf("bewaard: %s %zu\n",store[i].name,store[i].size);CHECK(live_blocks==base_blocks);
  for(size_t m=6;m>=1;m--){limit=m<<20;bool ok=play("krapmem",wad,level,&r);printf("geheugen, limiet %zu MB: %s piek %zu KB '%s'\n",m,ok?"goed":"FOUT",r.peak_memory/1024,r.message);}limit=6<<20;
  size_t vol=mem_size;for(size_t cut=vol;cut>100;cut=cut*7/10){mem_size=cut;bool ok=play("afgekapt",wad,level,&r);CHECK(ok==(cut==vol));}
  mem_wad=NULL;mem_size=0;host_files=false;}
 audio_time=0;audio_blocks=0;CHECK(play("demo",wad,demo,&r));printf("demo: piek %zu KB, %u beelden in %.2f s (%.0f/s), geluid %.0f us per blok '%s'\n",r.peak_memory/1024,r.frames,render_time,r.frames/render_time,1e6*audio_time/audio_blocks,r.message);
 for(size_t m=6;m>=2;m--){limit=m<<20;bool ok=play("krap",wad,level,&r);printf("limiet %zu MB: %s piek %zu KB '%s'\n",m,ok?"goed":"FOUT",r.peak_memory/1024,r.message);}limit=6<<20;
 int n=getenv("N")?atoi(getenv("N")):100;for(int i=0;i<n;i++){CHECK(play("herhaal",wad,i%3?level:quit,&r));CHECK(live_blocks==base_blocks);}
 printf("%d keer starten en stoppen, blokken over: %zd\n%s\n",n,(ssize_t)(live_blocks-base_blocks),fails?"FOUTEN":"ALLES GOED");return fails;}
