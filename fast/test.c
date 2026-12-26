// every function against a plain one, at every size and position, right up to the edge of readable memory
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
typedef unsigned char B; static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static int sg(int x){return (x>0)-(x<0);}
int main(int c,char**v){void*h=dlopen(v[1],RTLD_NOW);void*m=RTLD_DEFAULT;if(!h){puts(dlerror());return 1;}
#define G(r,n,...) r(*n)(__VA_ARGS__)=dlsym(h,#n+1);
 void*(*xmemcpy)(void*,const void*,size_t)=dlsym(h,"memcpy");void*(*xmemmove)(void*,const void*,size_t)=dlsym(h,"memmove");void*(*xmemset)(void*,int,size_t)=dlsym(h,"memset");int(*xmemcmp)(const void*,const void*,size_t)=dlsym(h,"memcmp");size_t(*xstrlen)(const char*)=dlsym(h,"strlen");void*(*xmemchr)(const void*,int,size_t)=dlsym(h,"memchr");
 size_t Z=1<<16;B*a=mmap(0,Z+8192,3,MAP_PRIVATE|MAP_ANON,-1,0),*b=mmap(0,Z+8192,3,MAP_PRIVATE|MAP_ANON,-1,0);mprotect(a,4096,0);mprotect(a+4096+Z,4096,0);mprotect(b,4096,0);mprotect(b+4096+Z,4096,0);a+=4096;b+=4096;B*ref=malloc(Z);long n=0;srand(7);
 for(long it=0;it<1500000;it++){size_t len=it%5==0?rand()%9000:rand()%300,lim=len+rand()%80+1,o=rand()%2?Z-len:rand()%(rand()%2?64:Z-len),p=rand()%2?Z-len:rand()%(rand()%2?64:Z-len);int k=it%6;
  if(k==0){for(int i=0;i<16;i++)b[rand()%Z]=rand();size_t w0=o>64?o-64:0,w1=o+len+64<Z?o+len+64:Z;for(size_t i=w0;i<w1;i++)ref[i]=a[i];for(size_t i=0;i<len;i++)ref[o+i]=b[p+i];if(xmemcpy(a+o,b+p,len)!=a+o)goto bad;for(size_t i=w0;i<w1;i++)if(ref[i]!=a[i])goto bad;}
  if(k==1){size_t q=o+rand()%200;q=q>100?q-100:0;if(q+len>Z)q=Z-len;for(int i=0;i<16;i++)a[rand()%Z]=rand();for(size_t i=0;i<Z&&it%50==1;i++)a[i]=rand();for(size_t i=0;i<len;i++)ref[i]=a[q+i];xmemmove(a+o,a+q,len);for(size_t i=0;i<len;i++)if(a[o+i]!=ref[i])goto bad;}
  if(k==2){int ch=rand();B l=o?a[o-1]:0,r=o+len<Z?a[o+len]:0;xmemset(a+o,ch,len);for(size_t i=0;i<len;i++)if(a[o+i]!=(B)ch)goto bad;if((o&&a[o-1]!=l)||(o+len<Z&&a[o+len]!=r))goto bad;}
  if(k==3){for(size_t i=0;i<len;i++)a[o+i]=b[p+i]=rand();if(len&&rand()%3)a[o+rand()%len]=rand();int w=0;for(size_t i=0;i<len&&!w;i++)w=a[o+i]-b[p+i];if(sg(w)!=sg(xmemcmp(a+o,b+p,len)))goto bad;}
  if(k==4){size_t l=len?len-1:0,at=Z-l-1-(rand()%2?0:rand()%200);for(size_t i=0;i<l;i++)a[at+i]=1+rand()%255;a[at+l]=0;if(xstrlen((char*)a+at)!=l)goto bad;}
  if(k==5){for(size_t i=0;i<len;i++)a[o+i]=rand()%255+1;if(len&&rand()%2)a[o+rand()%len]=0;void*w=0;for(size_t i=0;i<len&&!w;i++)if(!a[o+i])w=a+o+i;if(xmemchr(a+o,0,len)!=w)goto bad;}
  n++;continue;bad:printf("WRONG: function %d, length %zu, at %zu and %zu\n",k,len,o,p);return 1;}
 printf("%ld checks, all right\n",n);
 B*x=aligned_alloc(64,1<<26),*y=aligned_alloc(64,1<<26);memset(x,1,1<<26);memset(y,2,1<<26);size_t sz[]={7,16,31,64,130,300,1000,4000,16000,200000,8000000};void*(*volatile f[2])(void*,const void*,size_t)={(void*)dlsym(RTLD_DEFAULT,"memcpy"),xmemcpy};
 for(int i=0;i<11;i++){size_t s=sz[i],r=s<5000?4000000:(size_t)4e9/s;double t[2];for(int k=0;k<2;k++){t[k]=now();for(size_t j=0;j<r;j++)f[k](x+(j&15),y+(j*7&31),s);t[k]=(now()-t[k])/r*1e9;}printf("copy %8zu: musl %9.1f ns, ours %9.1f ns  %.1fx\n",s,t[0],t[1],t[0]/t[1]);}
 return 0;}
