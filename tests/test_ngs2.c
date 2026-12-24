/* SPDX-License-Identifier: GPL-2.0-or-later */
/* libSceNgs2 (src/runtime_ngs2.c): a sampler voice with PCM blocks is mixed into the first render
 * buffer at the game's levels and through its filters, reports its state, and ends when its blocks
 * run out. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/runtime_ngs2.c"

uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    (void)table; (void)count; (void)name;
    return 0;
}
/* No ATRAC9 decoder in this test. */
void *resogun_atrac9_open(const uint8_t config[4],int *channels,int *bytes,int *samples) {
    (void)config; (void)channels; (void)bytes; (void)samples;
    return NULL;
}
void resogun_atrac9_close(void *handle) { (void)handle; }
void resogun_atrac9_reset(void *handle) { (void)handle; }
int resogun_atrac9_decode(void *handle,const uint8_t *data,int size,float *out) {
    (void)handle; (void)data; (void)size; (void)out;
    return 0;
}
void (*runtime_read_hook)(const void *data,uint64_t bytes);
static int ambience=100;
int resogun_gpu_ambience_volume(void) { return ambience; }

enum { GRAIN=256 };
static uint64_t system_handle, rack, voice;
static float out[GRAIN*8];

static void render(void) {
    Ngs2RenderBuffer buffer={out,sizeof out,0x18,8};
    assert(ngs2_system_render(system_handle,&buffer,1)==0);
}
static uint32_t flags(void) {
    uint32_t state[12];
    assert(ngs2_voice_state(voice,state,0x30)==0);
    return state[0];
}
static void event(uint32_t id) {
    uint32_t param[3]={0xc,6,id};
    assert(ngs2_voice_control(voice,param)==0);
}

/* A sound file as the game reads it: `n` waves of 0x40 bytes each, channels[i] wide, looping or not. */
typedef struct { uint32_t channels, looping, samples; } Wave;
static uint8_t sound_file[0x8000];
static uint32_t wave_at[200];
static void put(uint32_t at,uint32_t v) { memcpy(sound_file+at,&v,4); }
static uint32_t make_sound_file(const Wave *waves,uint32_t n) {
    memset(sound_file,0,sizeof sound_file);
    memcpy(sound_file,"SXDF",4);
    memcpy(sound_file+0x60,"TONE",4); put(0x64,6); /* another chunk first, of a size that needs filling up */
    const uint32_t table=0x70+8, records=table+8+4*n, bytes=8+4*n+0x2c*n, data=(table+bytes+3)&~3u;
    memcpy(sound_file+0x70,"WAVE",4); put(0x74,bytes); put(table+4,n);
    memcpy(sound_file+data,"DATA",4); put(data+4,n*0x40);
    for (uint32_t i=0;i<n;++i) {
        const uint32_t r=records+0x2c*i;
        wave_at[i]=data+8+0x40*i;
        put(table+8+4*i,r-(table+8+4*i));
        put(r,1); put(r+4,0xff0021|waves[i].channels<<8); put(r+8,48000); put(r+0x14,waves[i].samples);
        put(r+0x18,waves[i].looping ? 0x1c : UINT32_MAX); put(r+0x20,0x40); put(r+0x24,wave_at[i]-(r+0x24));
    }
    const uint32_t size=data+8+n*0x40;
    put(8,size);
    assert(size<=sizeof sound_file && wave_at[n-1]+0x40==size);
    return size;
}
static int wave_is_ambience(uint32_t i) { return is_ambience(sound_file+wave_at[i]); }

/* How loud (RMS over RMS) a tone of `hz` comes through filter 0 set to {type, fc, q, level}. */
static float response(uint32_t type,float fc,float q,float level,float hz) {
    static float tone[48000];
    double in=0, sum=0;
    for (int i=0;i<48000;++i) tone[i]=0.5f*sinf(6.2831853f*hz*(float)i/48000);
    uint32_t setup[10]={0x28,0x10000000,0x18,1,48000,0,0,0,0,0}, block[8]={0,sizeof tone,0,0,0,0,0,0};
    struct { uint32_t head[2]; const void *data; uint32_t flags, count; const void *blocks; } blocks={{0x20,0x10000001},tone,0,1,block};
    struct { uint32_t head[2]; uint32_t index, location, type, mask; float value[5]; uint32_t reserved; } filter={{0x30,0x1000000a},0,0,type,0,{fc,q,level},0};
    float left[8]={1.0f};
    struct { uint32_t head[2]; uint32_t matrix, count; const float *levels; } matrix={{0x18,1},0,8,left};
    assert(ngs2_voice_control(voice,setup)==0 && ngs2_voice_control(voice,&blocks)==0);
    assert(ngs2_voice_control(voice,&matrix)==0 && ngs2_voice_control(voice,&filter)==0);
    event(0);
    for (int g=0;g<180;++g) {
        assert(ngs2_voice_control(voice,&filter)==0); /* resent every frame, as the game does */
        render();
        for (int i=0;g>=90 && i<GRAIN;++i) { sum+=(double)out[i*8]*out[i*8]; in+=0.125*MASTER_LEVEL*MASTER_LEVEL; }
    }
    event(1);
    return (float)sqrt(sum/in);
}

int main(void) {
    Ngs2SystemOption system_option={.size=0x40,.max_grain=GRAIN,.num_grain=GRAIN,.sample_rate=48000};
    assert(ngs2_system_create_alloc(&system_option,&system_option,&system_handle)==0);
    struct { Ngs2RackOption head; uint32_t tail[10]; } rack_option={.head={.size=0xa8,.max_grain=GRAIN,.max_voices=4}};
    assert(ngs2_rack_create_alloc(system_handle,0x1000,&rack_option.head,&rack_option,&rack)==0);
    assert(ngs2_rack_voice(rack,1,&voice)==0);
    assert(flags()==0);

    /* Setup: 16-bit mono at half the system rate, so every input sample covers two output ones. */
    uint32_t setup[10]={0x28,0x10000000,0x12,1,24000,0,0,0,0,0};
    assert(ngs2_voice_control(voice,setup)==0);
    static int16_t wave[300];
    for (int i=0;i<300;++i) wave[i]=16384;
    uint32_t block[8]={0,sizeof wave,0,0,0,0,0x1234,0};
    struct { uint32_t head[2]; const void *data; uint32_t flags, count; const void *blocks; } blocks={{0x20,0x10000001},wave,0,1,block};
    assert(ngs2_voice_control(voice,&blocks)==0);
    render();
    assert(out[0]==0.0f); /* not started yet */
    event(0);
    render();
    const float level=0.5f*MIX_LEVEL*0.7071f;
    assert(fabsf(out[0]-level)<1e-4f && fabsf(out[1]-level)<1e-4f && out[2]==0.0f);
    assert(fabsf(out[(GRAIN-1)*8]-level)<1e-4f);
    assert(flags()==3);
    uint64_t state[6];
    assert(ngs2_voice_state(voice,state,0x30)==0 && state[4]==0x1234 && state[2]>=128 && state[2]<=130);
    /* 300 samples last 600 output frames: the third grain ends the voice. */
    render();
    assert(flags()==3);
    render();
    assert(flags()==0 && out[(GRAIN-1)*8]==0.0f);

    /* A repeated block keeps playing; stop ends it. */
    block[2]=UINT32_MAX;
    assert(ngs2_voice_control(voice,&blocks)==0);
    event(0);
    for (int i=0;i<8;++i) render();
    assert(flags()==3 && fabsf(out[0]-level)<1e-4f);
    event(4);
    render();
    assert(flags()==1 && out[0]==0.0f);
    event(5);
    render();
    assert(fabsf(out[0]-level)<1e-4f);
    event(1);
    render();
    assert(flags()==0 && out[0]==0.0f);

    /* Matrix levels and the port 0 volume place the voice: right channel only, at 0.5*0.25. */
    float levels[8]={0,0.5f,0,0,0,0,0,0};
    struct { uint32_t head[2]; uint32_t matrix, count; const float *levels; } matrix={{0x18,1},0,8,levels};
    assert(ngs2_voice_control(voice,&matrix)==0);
    struct { uint32_t head[2]; uint32_t port; float level; } volume={{0x10,2},0,0.25f};
    assert(ngs2_voice_control(voice,&volume)==0);
    assert(ngs2_voice_control(voice,&blocks)==0);
    event(0);
    render();
    assert(out[0]==0.0f && fabsf(out[1]-0.5f*0.5f*0.25f*MASTER_LEVEL)<1e-4f);
    event(1);
    levels[0]=1.0f; levels[1]=1.0f; volume.level=1.0f;
    assert(ngs2_voice_control(voice,&matrix)==0 && ngs2_voice_control(voice,&volume)==0);

    /* HE-VAG, mono at the system rate: predictor 0 and shift 0 make every code c a sample c*4096. */
    uint32_t vag_setup[10]={0x28,0x10000000,0x1c,1,48000,0,0,0,0,0};
    assert(ngs2_voice_control(voice,vag_setup)==0);
    static uint8_t vag[16*20];
    for (int f=0;f<20;++f) memset(vag+f*16+2,0x11,14);
    uint32_t vag_block[8]={0,sizeof vag,0,0,0,0,0,0};
    struct { uint32_t head[2]; const void *data; uint32_t flags, count; const void *blocks; } vag_blocks={{0x20,0x10000001},vag,0,1,vag_block};
    assert(ngs2_voice_control(voice,&vag_blocks)==0);
    event(0);
    render();
    const float vag_level=0.125f*MASTER_LEVEL;
    assert(fabsf(out[0]-vag_level)<1e-4f && fabsf(out[(GRAIN-1)*8+1]-vag_level)<1e-4f && flags()==3);
    for (int i=0;i<3;++i) render(); /* 560 samples: over within three grains */
    assert(flags()==0);

    /* A stereo voice's levels are output-major (levels[out*2+in], as the game sends them):
       identity sends the left input left and the right input right. */
    uint32_t stereo_setup[10]={0x28,0x10000000,0x12,2,48000,0,0,0,0,0};
    assert(ngs2_voice_control(voice,stereo_setup)==0);
    static int16_t stereo[2*300];
    for (int i=0;i<300;++i) { stereo[2*i]=16384; stereo[2*i+1]=-8192; }
    uint32_t stereo_block[8]={0,sizeof stereo,0,0,0,0,0,0};
    struct { uint32_t head[2]; const void *data; uint32_t flags, count; const void *blocks; } stereo_blocks={{0x20,0x10000001},stereo,0,1,stereo_block};
    float stereo_levels[16]={1.0f,0,0,1.0f};
    struct { uint32_t head[2]; uint32_t matrix, count; const float *levels; } stereo_matrix={{0x18,1},0,16,stereo_levels};
    assert(ngs2_voice_control(voice,&stereo_matrix)==0 && ngs2_voice_control(voice,&stereo_blocks)==0);
    event(0);
    render();
    assert(fabsf(out[0]-0.5f*MASTER_LEVEL)<1e-4f && fabsf(out[1]+0.25f*MASTER_LEVEL)<1e-4f && out[3]==0.0f);
    event(1);

    /* The courses' background sounds have four channels: each input goes out at its own levels,
       and one at zero is not heard. */
    uint32_t quad_setup[10]={0x28,0x10000000,0x12,4,48000,0,0,0,0,0};
    assert(ngs2_voice_control(voice,quad_setup)==0);
    static int16_t quad[4*300];
    for (int i=0;i<300;++i) for (int c=0;c<4;++c) quad[4*i+c]=(int16_t)(4096*(c+1));
    uint32_t quad_block[8]={0,sizeof quad,0,0,0,0,0,0};
    struct { uint32_t head[2]; const void *data; uint32_t flags, count; const void *blocks; } quad_blocks={{0x20,0x10000001},quad,0,1,quad_block};
    float quad_levels[32]={0};
    quad_levels[0*4+0]=0.5f; quad_levels[1*4+2]=0.25f; quad_levels[4*4+1]=1.0f; quad_levels[7*4+3]=0.125f;
    struct { uint32_t head[2]; uint32_t matrix, count; const float *levels; } quad_matrix={{0x18,1},0,32,quad_levels};
    assert(ngs2_voice_control(voice,&quad_matrix)==0 && ngs2_voice_control(voice,&quad_blocks)==0);
    event(0);
    render();
    const float quad_out[8]={0.125f*0.5f,0.375f*0.25f,0,0,0.25f,0,0,0.5f*0.125f};
    for (int o=0;o<8;++o) assert(fabsf(out[(GRAIN-1)*8+o]-quad_out[o]*MASTER_LEVEL)<1e-4f);
    memset(quad_levels,0,sizeof quad_levels);
    assert(ngs2_voice_control(voice,&quad_matrix)==0 && ngs2_voice_control(voice,&quad_blocks)==0);
    event(0);
    render();
    for (int i=0;i<GRAIN*8;++i) assert(out[i]==0.0f);
    event(1);

    /* The ambience volume: a course's file is ambience but for the cup sounds (pairs of short mono
       waves of equal length); of the file the courses share, the first 57 waves; other files nothing. */
    const Wave course[8]={{4,1,5000},{1,0,700},{1,0,700},{1,0,900},{1,0,900},{1,0,800},{2,0,300},{2,0,300}};
    uint32_t file_bytes=make_sound_file(course,8);
    assert(runtime_read_hook==sound_file_read);
    runtime_read_hook(sound_file,file_bytes);
    for (uint32_t i=0;i<8;++i) assert(wave_is_ambience(i)==!(i>=1 && i<=4));
    assert(!is_ambience(sound_file) && !is_ambience(sound_file+file_bytes) && !is_ambience(sound_file-1));
    static Wave shared[120];
    for (uint32_t i=0;i<120;++i) shared[i]=(Wave){i==3 ? 4 : 1,i<60,1000+i/2};
    file_bytes=make_sound_file(shared,120);
    runtime_read_hook(sound_file,file_bytes); /* read over the last one: that one is forgotten */
    for (uint32_t i=0;i<120;++i) assert(wave_is_ambience(i)==(i<57));
    shared[3].channels=1;
    file_bytes=make_sound_file(shared,120);
    runtime_read_hook(sound_file,file_bytes);
    for (uint32_t i=0;i<120;++i) assert(!wave_is_ambience(i));
    const Wave effects[3]={{1,1,500},{1,1,600},{2,0,700}};
    file_bytes=make_sound_file(effects,3);
    runtime_read_hook(sound_file,file_bytes);
    for (uint32_t i=0;i<3;++i) assert(!wave_is_ambience(i));
    /* Part of a file, or a damaged one, marks nothing and reads nothing past its end. */
    file_bytes=make_sound_file(course,8);
    for (uint32_t have=0;have<file_bytes;have+=4) {
        uint8_t *part=malloc(have+1);
        memcpy(part,sound_file,have);
        runtime_read_hook(part,have);
        assert(!is_ambience(part+wave_at[0]) || have>=wave_at[0]-8);
        free(part);
    }
    put(0x70+8+4,0x7fffffff);
    runtime_read_hook(sound_file,file_bytes);
    for (uint32_t i=0;i<8;++i) assert(!wave_is_ambience(i));

    /* Only those sounds follow it, squared: 50 is a quarter, 200 four times, 0 nothing. */
    file_bytes=make_sound_file(course,8);
    runtime_read_hook(sound_file,file_bytes);
    uint32_t loop_setup[10]={0x28,0x10000000,TYPE_VAG,1,48000,0,0,0,0,0}, loop_block[8]={0,0x40,UINT32_MAX,0,0,0,0,0};
    float one[8]={0.1f}; /* quiet enough for 200: the mixer stops at 1 */
    struct { uint32_t head[2]; uint32_t matrix, count; const float *levels; } one_matrix={{0x18,1},0,8,one};
    float peaks[2][4];
    for (int cup=0;cup<2;++cup) {
        for (int i=2;i<0x40;++i) if (i%16>1) sound_file[wave_at[cup]+(uint32_t)i]=(uint8_t)(i*37);
        struct { uint32_t head[2]; const void *data; uint32_t flags, count; const void *blocks; } loop_blocks={{0x20,0x10000001},sound_file+wave_at[cup],0,1,loop_block};
        static const int volumes[4]={100,50,200,0};
        for (int k=0;k<4;++k) {
            ambience=volumes[k];
            assert(ngs2_voice_control(voice,loop_setup)==0 && ngs2_voice_control(voice,&one_matrix)==0 && ngs2_voice_control(voice,&loop_blocks)==0);
            event(0);
            render();
            float peak=0;
            for (int i=0;i<GRAIN;++i) if (fabsf(out[i*8])>peak) peak=fabsf(out[i*8]);
            peaks[cup][k]=peak;
            event(1);
        }
    }
    ambience=100;
    assert(peaks[0][0]>0.001f && fabsf(peaks[0][1]/peaks[0][0]-0.25f)<1e-3f && fabsf(peaks[0][2]/peaks[0][0]-4.0f)<1e-3f && peaks[0][3]==0.0f);
    assert(peaks[1][0]>0.001f && peaks[1][1]==peaks[1][0] && peaks[1][2]==peaks[1][0] && peaks[1][3]==peaks[1][0]);

    /* Filters: a low shelf turns the lows down to its level and leaves the highs, a high shelf the
       other way round, a peaking one acts around its frequency; the plain types pass one side. */
    #define NEAR(value,wanted) assert(fabsf((value)-(wanted))<0.03f)
    NEAR(response(FILTER_LOW_SHELF,1000,0.7f,0.25f,60),0.25f);
    NEAR(response(FILTER_LOW_SHELF,1000,0.7f,0.25f,15000),1.0f);
    NEAR(response(FILTER_LOW_SHELF,1000,0.7f,0.25f,1000),0.5f);
    NEAR(response(FILTER_HIGH_SHELF,1000,0.7f,0.25f,60),1.0f);
    NEAR(response(FILTER_HIGH_SHELF,1000,0.7f,0.25f,15000),0.25f);
    NEAR(response(FILTER_PEAKING,2000,1.0f,0.1f,2000),0.1f);
    NEAR(response(FILTER_PEAKING,2000,1.0f,0.1f,60),1.0f);
    NEAR(response(FILTER_LOWPASS,1000,0.7071f,0,60),1.0f);
    NEAR(response(FILTER_LOWPASS,1000,0.7071f,0,12000),0.0f);
    NEAR(response(FILTER_HIGHPASS,1000,0.7071f,0,60),0.0f);
    NEAR(response(FILTER_HIGHPASS,1000,0.7071f,0,12000),1.0f);
    NEAR(response(FILTER_BANDPASS_PEAK,1000,1.0f,0,1000),1.0f);
    NEAR(response(FILTER_NOTCH,1000,1.0f,0,1000),0.0f);
    NEAR(response(FILTER_LOWPASS_1,1000,0,0,60),1.0f);
    NEAR(response(FILTER_LOWPASS_1,1000,0,0,1000),0.7071f);
    NEAR(response(FILTER_HIGHPASS_1,1000,0,0,1000),0.7071f);
    NEAR(response(FILTER_OFF,1000,1.0f,0.5f,1000),1.0f);
    NEAR(response(99,1000,1.0f,0.5f,1000),1.0f); /* unknown: left alone */
    /* The next sound in the slot starts without them, and a level of zero is no NaN. */
    assert(response(FILTER_LOW_SHELF,750,0.7244f,0,60)<0.01f);
    assert(ngs2_voice_control(voice,quad_setup)==0 && sampler_voice(voice)->num_filters==0);

    assert(ngs2_rack_destroy(rack,NULL)==0);
    assert(ngs2_system_destroy(system_handle,NULL)==0);
    puts("ngs2: ok");
    return 0;
}
