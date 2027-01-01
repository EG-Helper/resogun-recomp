/* SHA-1 (FIPS 180-1): symbol NIDs (runtime_module.c) and the checksum of the ground maps
 * (runtime_game.c). Not for anything that must stand up to an attacker. */
#ifndef RESOGUN_SHA1_H
#define RESOGUN_SHA1_H

#include <stdint.h>
#include <string.h>

typedef struct { uint32_t h[5]; unsigned char block[64]; uint64_t size; } Sha1;

static inline uint32_t sha1_rol(uint32_t v, int n) { return v<<n | v>>(32-n); }
static inline void sha1_block(uint32_t h[5], const unsigned char *b) {
    uint32_t w[80];
    for (int i=0;i<16;++i) w[i]=(uint32_t)b[i*4]<<24 | (uint32_t)b[i*4+1]<<16 | (uint32_t)b[i*4+2]<<8 | b[i*4+3];
    for (int i=16;i<80;++i) w[i]=sha1_rol(w[i-3]^w[i-8]^w[i-14]^w[i-16],1);
    uint32_t a=h[0], c=h[2], d=h[3], e=h[4], bb=h[1];
    for (int i=0;i<80;++i) {
        uint32_t f, k;
        if (i<20) { f=(bb&c)|(~bb&d); k=0x5a827999; }
        else if (i<40) { f=bb^c^d; k=0x6ed9eba1; }
        else if (i<60) { f=(bb&c)|(bb&d)|(c&d); k=0x8f1bbcdc; }
        else { f=bb^c^d; k=0xca62c1d6; }
        uint32_t t=sha1_rol(a,5)+f+e+k+w[i];
        e=d; d=c; c=sha1_rol(bb,30); bb=a; a=t;
    }
    h[0]+=a; h[1]+=bb; h[2]+=c; h[3]+=d; h[4]+=e;
}
static inline void sha1_start(Sha1 *s) {
    static const uint32_t h[5]={0x67452301,0xefcdab89,0x98badcfe,0x10325476,0xc3d2e1f0};
    memcpy(s->h,h,sizeof h); s->size=0;
}
static inline void sha1_add(Sha1 *s, const void *data, size_t size) {
    const unsigned char *at=data;
    const size_t held=s->size%64;
    s->size+=size;
    if (held) {
        const size_t n=size<64-held ? size : 64-held;
        memcpy(s->block+held,at,n); at+=n; size-=n;
        if (held+n<64) return;
        sha1_block(s->h,s->block);
    }
    for (; size>=64; at+=64, size-=64) sha1_block(s->h,at);
    memcpy(s->block,at,size);
}
static inline void sha1_end(Sha1 *s, unsigned char out[20]) {
    static const unsigned char pad[64]={0x80};
    unsigned char bits[8];
    for (int i=0;i<8;++i) bits[i]=(unsigned char)(s->size*8>>(56-i*8));
    sha1_add(s,pad,1+(119-s->size%64)%64);
    sha1_add(s,bits,8);
    for (int i=0;i<20;++i) out[i]=(unsigned char)(s->h[i/4]>>(24-i%4*8));
}

#endif
