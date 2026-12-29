#pragma once
#include <stdint.h>
#include <math.h>
struct Listen {
    float h[81]={},buf[81]={},osc[1024];
    int head=0,sign=1,count=0;
    unsigned phase=0;
    void init(){
        float sum=0;
        for(int i=0;i<1024;i++)osc[i]=cosf(i*6.28318530718f/1024);
        for(int i=0;i<81;i++){
            int n=i-40;
            h[i]=(n?sinf(0.125f*3.14159265f*n)/(3.14159265f*n):0.125f)*(0.54f-0.46f*cosf(6.28318530718f*i/80));
            sum+=h[i];
        }
        for(float &x:h)x/=sum;
    }
    void reset(){for(float &x:buf)x=0;head=count=phase=0;sign=1;}
    // Four input samples per 48 kHz output. Zero selects divide-by-ten.
    int16_t next(const int16_t *in,unsigned tune){
        for(int k=0;k<4;k++){
            float x=in[k];
            if(tune){
                x*=osc[phase>>22];
                phase+=uint32_t((uint64_t(tune)<<32)/192000);
            }else{
                if(x>100 && sign<0){sign=1;count=(count+1)%10;}
                if(x< -100)sign=-1;
                x=fabsf(x)*(count<5?1:-1);
            }
            buf[head]=x;
            if(++head==81)head=0;
        }
        float y=0;
        for(int i=0,j=head;i<81;i++){y+=buf[j]*h[i];if(++j==81)j=0;}
        return int16_t(fmaxf(-32768,fminf(32767,y*2)));
    }
};
