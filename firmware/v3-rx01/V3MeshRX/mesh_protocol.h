#pragma once
// Receive-only subset of MeshCore companion protocol. See README for provenance.
#include <stdint.h>
#include <string.h>
namespace meshbench {
struct View {
    uint8_t type,route,hops,width;
    uint16_t payload;
    bool parse(const uint8_t *p,size_t len){
        if(len<3 || len>255 || (p[0]>>6)!=0)return false;
        type=(p[0]>>2)&15;route=p[0]&3;
        if(type>=12 && type<=14)return false;
        size_t index=(route==0||route==3)?5:1;
        if(len<=index)return false;
        uint8_t path=p[index++];
        hops=path&63;width=1+(path>>6);
        if(width>3 || unsigned(width)*hops>64)return false;
        index+=unsigned(width)*hops;
        if(index>=len || len-index>184)return false;
        payload=uint16_t(len-index);
        if(type==4 && payload<100)return false;
        if(type==3 && payload!=4)return false;
        return true;
    }
};
struct Reader {
    uint8_t data[176]={};
    uint16_t size=0, used=0,remaining=0;
    uint32_t last=0;
    int stage=0;
    void reset(){stage=0;used=size=remaining=0;}
    bool put(uint8_t c,uint32_t now){
        if(stage && now-last>1000)reset();
        last=now;
        if(stage==0){if(c=='<')stage=1;return false;}
        if(stage==1){size=c;stage=2;return false;}
        if(stage==2){
            size|=uint16_t(c)<<8;used=0;
            if(!size)reset();
            else if(size>sizeof data){remaining=size;stage=4;}
            else stage=3;
            return false;
        }
        if(stage==4){if(--remaining==0)reset();return false;}
        data[used++]=c;
        if(used==size){stage=0;return true;}
        return false;
    }
};
struct Output {
    uint8_t q[1024]={};
    size_t head=0,tail=0;
    uint32_t dropped=0;
    void clear(){head=tail=0;}
    size_t count()const{return head-tail;}
    void add(uint8_t v){q[head++%sizeof(q)]=v;}
    bool send(const uint8_t *data,size_t n){
        if(!n || n>176 || n+3>sizeof(q)-count()){++dropped;return false;}
        add('>');add(n&255);add(n>>8);
        for(size_t i=0;i<n;++i)add(data[i]);
        return true;
    }
    template<class Port> void drain(Port& port){
        if(!count())return;
        int freeBytes=port.availableForWrite();
        if(freeBytes<=0)return;
        size_t n=count(),at=tail%sizeof(q);
        if(n>sizeof(q)-at)n=sizeof(q)-at;
        if(n>size_t(freeBytes))n=freeBytes;
        if(n>64)n=64;
        tail+=port.write(q+at,n);
    }
};
inline void le32(uint8_t *p,uint32_t x){
    for(int k=0;k<4;k++){p[k]=uint8_t(x);x>>=8;}
}
struct Stats {
    uint32_t good=0,invalid=0,rxerr=0,adverts=0,flood=0,direct=0,oversize=0;
    int8_t rssi=0,snr4=0;
    View last{};
    void packet(const uint8_t* raw,size_t n,int power,int quarter,Output* dst){
        View v{};
        if(!v.parse(raw,n)){++invalid;return;}
        last=v;++good;
        if(v.route<2)++flood;else ++direct;
        if(v.type==4)++adverts;
        rssi=int8_t(power< -128?-128:(power>127?127:power));
        snr4=int8_t(quarter< -128?-128:(quarter>127?127:quarter));
        if(n>173){++oversize;return;}
        if(dst){
            uint8_t m[176]={0x88,uint8_t(snr4),uint8_t(rssi)};
            memcpy(m+3,raw,n);
            dst->send(m,n+3);
        }
    }
};
// No writes to radio, preferences, clock, contacts or channel keys.
inline void respond(const uint8_t *p,size_t n,const Stats& st,const uint8_t* pub,
                    uint32_t utc,uint32_t uptime,Output& tx){
    uint8_t r[82]={};
    if(n==2 && p[0]==22){
        r[0]=13;r[1]=10;
        memcpy(r+8,"27 Dec 2026",11);memcpy(r+20,"XIAO S3 Wio V3 RX only",22);
        memcpy(r+60,"V3-MeshRX-01",12);r[81]=1;
        tx.send(r,82);
    }else if(n>=8 && p[0]==1 && pub){
        r[0]=5;r[1]=4;memcpy(r+4,pub,32);
        r[47]=1;le32(r+48,917375);le32(r+52,62500);r[56]=7;r[57]=5;
        const char name[]="V3 RX only";memcpy(r+58,name,sizeof(name)-1);
        tx.send(r,58+sizeof(name)-1);
    }else if(p[0]==4 && (n==1||n==5)){
        r[0]=2;tx.send(r,5);r[0]=4;tx.send(r,5);
    }else if(n==1 && p[0]==5 && utc){
        r[0]=9;le32(r+1,utc);tx.send(r,5);
    }else if(n==1 && p[0]==10){
        r[0]=10;tx.send(r,1);
    }else if(n==2 && p[0]==56 && p[1]==2){
        r[0]=24;r[1]=2;le32(r+2,st.good);le32(r+18,st.flood);le32(r+22,st.direct);
        le32(r+26,st.invalid+st.rxerr);tx.send(r,30);
    }else if(n==2 && p[0]==56 && !p[1]){
        r[0]=24;le32(r+4,uptime);tx.send(r,11);
    }else{
        r[0]=1;r[1]=1;tx.send(r,2);
    }
}
}
