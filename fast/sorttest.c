#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
typedef void Q(void*,size_t,size_t,int(*)(const void*,const void*));static double now(){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static int ci(const void*a,const void*b){int x=*(int*)a,y=*(int*)b;return (x>y)-(x<y);}static int cs(const void*a,const void*b){return strcmp(*(char**)a,*(char**)b);}static int cc(const void*a,const void*b){return *(unsigned char*)a-*(unsigned char*)b;}static int bad(const void*a,const void*b){return rand()%3-1;}
int main(int ac,char**av){void*h=dlopen(av[1],RTLD_NOW);Q*q=(Q*)dlsym(h,"qsort"),*m=(Q*)qsort;srand(3);long k=0;
 for(int it=0;it<60000;it++){size_t n=it%400==0?rand()%30000:rand()%300,w=(size_t[]){1,3,4,8,12,16,20,24,40}[it%9];char*a=malloc(n*w+64),*b=malloc(n*w+64);memset(a+n*w,77,64);int kind=rand()%6;for(size_t i=0;i<n;i++){int v=kind==0?rand():kind==1?(int)i:kind==2?(int)(n-i):kind==3?rand()%4:kind==4?7:(int)(i<n/2?i:n-i);char t[40]={0};if(w<4)t[0]=v;else memcpy(t,&v,4);if(w>4)memcpy(t+w-4>t+4?t+w-4:t+4,&v,w>=8?4:0);memcpy(a+i*w,t,w);}memcpy(b,a,n*w);q(a,n,w,w<4?cc:ci);m(b,n,w,w<4?cc:ci);if(memcmp(a,b,n*w)){printf("WRONG n %zu w %zu kind %d\n",n,w,kind);return 1;}for(int i=0;i<64;i++)if(a[n*w+i]!=77){puts("wrote too far");return 1;}if(it%20==0)q(a,n,w,bad);for(int i=0;i<64;i++)if(a[n*w+i]!=77){puts("wrote too far");return 1;}free(a);free(b);k++;}
 printf("%ld sorts, all right\n",k);int*a=malloc(4000000),*b=malloc(4000000);char**s=malloc(8*300000),**t=malloc(8*300000);for(int i=0;i<1000000;i++)a[i]=b[i]=rand();for(int i=0;i<300000;i++){char x[40];sprintf(x,"line %d fox",rand());s[i]=t[i]=strdup(x);}
 double z=now();m(a,1000000,4,ci);double y=now();q(b,1000000,4,ci);double x=now();m(s,300000,8,cs);double w=now();q(t,300000,8,cs);double u=now();printf("1M numbers: musl %.0f ms, ours %.0f ms; 300k texts: musl %.0f ms, ours %.0f ms\n",(y-z)*1e3,(x-y)*1e3,(w-x)*1e3,(u-w)*1e3);}
