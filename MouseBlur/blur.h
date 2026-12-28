#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

enum { W=256, H=256, PAD=80, N=64, HIST=32 };
typedef struct { double x,y,t; } Point;
static Point track[HIST];
static uint64_t sum[H*W], sprite[96*96];
static uint32_t pixels[H*W];
static int sw,sh,hx,hy;
// Integrate premultiplied alpha and colour over a continuous shutter interval.
// Pack four channels into 16-bit lanes. 64 exposures fit without overflow.
typedef struct { int x,y,w,h; } Rect;
static Rect prev;
static Rect expose(double ms){
    int left=PAD,top=PAD,right=PAD+sw,bottom=PAD+sh;
    int xs[N],ys[N];
    int k=1;
    for(int i=0;i<N;i++){
        double t=track[0].t-ms*(i+0.5)/N;
        while(k<HIST-1 && track[k].t>t) k++;
        Point a=track[k-1],b=track[k];
        double f=a.t>b.t?fmin(1,(a.t-t)/(a.t-b.t)):0;
        int x=PAD+lround(a.x+(b.x-a.x)*f-track[0].x);
        int y=PAD+lround(a.y+(b.y-a.y)*f-track[0].y);
        xs[i]=x; ys[i]=y;
        if(x<left) left=x;
        if(y<top) top=y;
        if(x+sw>right) right=x+sw;
        if(y+sh>bottom) bottom=y+sh;
    }
    Rect next={left,top,right-left,bottom-top};
    // Include the previous footprint to erase the end of a longer streak.
    if(prev.w){
        if(prev.x<left) left=prev.x;
        if(prev.y<top) top=prev.y;
        if(prev.x+prev.w>right) right=prev.x+prev.w;
        if(prev.y+prev.h>bottom) bottom=prev.y+prev.h;
    }
    prev=next;
    for(int y=top;y<bottom;y++)
        memset(sum+y*W+left,0,(right-left)*sizeof(*sum));
    for(int i=0;i<N;i++)
        for(int j=0;j<sh;j++)
            for(int l=0;l<sw;l++) sum[(ys[i]+j)*W+xs[i]+l]+=sprite[j*sw+l];
    for(int y=top;y<bottom;y++) for(int i=y*W+left;i<y*W+right;i++){
        uint64_t v=(sum[i]+0x0020002000200020ULL)>>6;
        pixels[i]=(v&255)|((v>>8)&0xff00)|((v>>16)&0xff0000)|((v>>24)&0xff000000);
    }
    return (Rect){left,top,right-left,bottom-top};
}
static int selftest(void){
    sw=sh=1; sprite[0]=0x00ff00ff00ff00ffULL;
    expose(8); if(pixels[PAD*W+PAD]!=0xffffffff) return 1;
    track[0]=(Point){32,0,8};
    expose(8); int total=0;
    for(int i=0;i<W*H;i++) total+=pixels[i]&255;
    return !(total>=245 && total<=265 && pixels[PAD*W+PAD-16] && !pixels[PAD*W+PAD+1]);
}
