#include "../dsp_internal.h"
#include "../chain_telemetry.h"
#include "../srconv_neon.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(DSP_TEST_ALSA_HOOK) || (defined(DSP_TEST_BT_HOOK) && defined(__linux__))
#include <dlfcn.h>
#include <unistd.h>
#endif

#ifdef DSP_TEST_ALSA_HOOK
#include <errno.h>
#include "mock_alsa.h"

long snd_pcm_writei(void *pcm, const void *buffer, unsigned long frames);
int snd_pcm_hw_params(void *pcm, void *params);
int snd_pcm_hw_params_set_buffer_time_near(void *pcm, void *params, unsigned int *val, int *dir);
int snd_pcm_hw_params_set_period_time_near(void *pcm, void *params, unsigned int *val, int *dir);
int snd_pcm_sw_params_set_start_threshold(void *pcm, void *swparams, unsigned long val);
int snd_pcm_close(void *pcm);
#endif
#ifdef DSP_TEST_BT_HOOK
#include "mock_bt.h"
#endif

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); return 1; } } while (0)
#define RATE 48000
#define FRAMES 48000

static void put32(unsigned char *p, unsigned int n) { p[0]=(unsigned char)n; p[1]=(unsigned char)(n>>8); p[2]=(unsigned char)(n>>16); p[3]=(unsigned char)(n>>24); }
static void putbe(unsigned char *p, unsigned int n) { p[0]=(unsigned char)(n>>24); p[1]=(unsigned char)(n>>16); p[2]=(unsigned char)(n>>8); p[3]=(unsigned char)n; }
static size_t vorbis(unsigned char *p, const char *a, const char *b) {
    size_t n=0, l=strlen(a), m=strlen(b);
    put32(p+n,0); n+=4; put32(p+n,2); n+=4; put32(p+n,(unsigned int)l); n+=4; memcpy(p+n,a,l); n+=l;
    put32(p+n,(unsigned int)m); n+=4; memcpy(p+n,b,m); n+=m; return n;
}

static double gain_at(dsp_engine *e, double f) {
    float in[2*FRAMES], out[2*FRAMES]; double a=0,b=0;
    int i;
    for (i=0;i<FRAMES;++i) { in[2*i]=(float)(0.05*sin(2*3.14159265358979323846*f*i/RATE)); in[2*i+1]=in[2*i]; }
    if (dsp_process(e,DSP_FLOAT_LE,in,out,FRAMES)!=0) return -1;
    for (i=FRAMES/2;i<FRAMES;++i) { double s=sin(2*3.14159265358979323846*f*i/RATE), c=cos(2*3.14159265358979323846*f*i/RATE); a+=out[2*i]*s; b+=out[2*i]*c; }
    return sqrt(a*a+b*b)*2/(FRAMES/2)/0.05;
}

static int peq(void) {
    dsp_config c; dsp_engine *e; int t; double expected;
    for (t=DSP_PEAK;t<=DSP_HIGH_PASS;++t) {
        dsp_config_init(&c); c.eq.auto_preamp=0; c.eq.count=1; c.eq.filters[0].type=(dsp_filter_type)t;
        c.eq.filters[0].frequency=1000; c.eq.filters[0].gain_db=6; c.eq.filters[0].q=0.7071;
        e=dsp_create(RATE); CHECK(e); CHECK(dsp_set_config(e,&c)==DSP_OK);
        expected=t==DSP_PEAK ? 6 : (t==DSP_LOW_SHELF || t==DSP_HIGH_SHELF ? 3 : -3.0103);
        if (t==DSP_LOW_SHELF || t==DSP_HIGH_SHELF) expected=3;
        CHECK(fabs(dsp_linear_to_db(gain_at(e,1000))-expected)<0.1);
        dsp_destroy(e);
    }
    dsp_config_init(&c); c.eq.auto_preamp=1; c.eq.count=1; c.eq.filters[0].gain_db=12;
    CHECK(dsp_eq_peak_db(&c.eq,RATE)>11.99); CHECK(dsp_eq_auto_preamp(&c.eq,RATE)<-11.99);
    e=dsp_create(RATE); CHECK(e); CHECK(dsp_set_config(e,&c)==DSP_OK);
    { float in[2*FRAMES], out[2*FRAMES]; int i; for(i=0;i<FRAMES;++i) in[2*i]=in[2*i+1]=(float)(0.99*sin(i*0.13)); CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,FRAMES)==DSP_OK); for(i=0;i<FRAMES*2;++i) CHECK(fabs(out[i])<=1.0f); }
    dsp_destroy(e); return 0;
}

static int band_balance(void) {
    dsp_config c; dsp_engine *e; float in[2*FRAMES], out[2*FRAMES]; int i;
    dsp_config_init(&c); c.eq.auto_preamp=0; c.eq.count=16; c.balance=6;
    for(i=0;i<16;++i) { c.eq.filters[i].frequency=100.0+i*700.0; c.eq.filters[i].gain_db=0; c.eq.filters[i].q=1; }
    e=dsp_create(RATE); CHECK(e); CHECK(dsp_set_config(e,&c)==DSP_OK);
    for(i=0;i<FRAMES;++i) in[2*i]=in[2*i+1]=0.5f;
    CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,FRAMES)==DSP_OK);
    CHECK(fabs(out[2*(FRAMES-1)]-0.5f*dsp_db_to_linear(-6))<1e-6);
    CHECK(out[2*(FRAMES-1)+1]==0.5f);
    dsp_destroy(e); return 0;
}

static int sony_eq10(void) {
    static const int bands[]={1,5,8};
    static const double frequencies[]={62,1000,8000};
    static const double requested[]={3,-4,12}, expected[]={3,-4,10};
    double gains[DSP_SONY_EQ10_BANDS]={0}, signature;
    uint32_t bits[]={0x7fc12345,0x80000000,0x00000001,0x3f800000}, copy[4];
    dsp_config c;
    dsp_engine *e=dsp_create(RATE);
    int i;
    CHECK(e);
    dsp_config_init(&c);
    c.limiter=0;
    c.eq.auto_preamp=0;
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    CHECK(dsp_set_sony_eq10(e,1,gains)==DSP_OK);
    CHECK(dsp_process(e,DSP_FLOAT_LE,bits,copy,2)==DSP_OK && memcmp(bits,copy,sizeof(bits))==0);
    {
        float in[256], out[256];
        double delta=0;
        gains[5]=6;
        CHECK(dsp_set_sony_eq10(e,1,gains)==DSP_OK);
        for (i=0;i<128;++i) in[2*i]=in[2*i+1]=(float)(0.5*sin(2*DSP_PI*1000*i/RATE));
        CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,128)==DSP_OK);
        for (i=0;i<256;++i) if (fabs(in[i]-out[i])>delta) delta=fabs(in[i]-out[i]);
        CHECK(delta>0.001 && delta<0.01);
    }
    for (i=0;i<3;++i) {
        memset(gains,0,sizeof(gains));
        gains[bands[i]]=requested[i];
        CHECK(dsp_set_sony_eq10(e,1,gains)==DSP_OK);
        CHECK(fabs(dsp_linear_to_db(gain_at(e,frequencies[i]))-expected[i])<0.01);
    }
    CHECK(dsp_set_direct_source(e,1)==DSP_OK);
    CHECK(dsp_process(e,DSP_FLOAT_LE,bits,copy,2)==DSP_OK && memcmp(bits,copy,sizeof(bits))==0);
    CHECK(dsp_set_direct_source(e,0)==DSP_OK);
    CHECK(dsp_set_sony_eq10(e,0,gains)==DSP_OK);
    CHECK(fabs(gain_at(e,8000)-1)<1e-6);
    CHECK(dsp_process(e,DSP_FLOAT_LE,bits,copy,2)==DSP_OK && memcmp(bits,copy,sizeof(bits))==0);

    c.tuning=DSP_TUNING_WM1Z;
    c.eq.count=DSP_MAX_BANDS;
    for (i=0;i<c.eq.count;++i) c.eq.filters[i].gain_db=0.25;
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    signature=gain_at(e,1000);
    for (i=0;i<DSP_SONY_EQ10_BANDS;++i) gains[i]=0.5;
    gains[5]=3;
    CHECK(dsp_set_sony_eq10(e,1,gains)==DSP_OK);
    CHECK(dsp_linear_to_db(gain_at(e,1000)/signature)>3.0);
    CHECK(dsp_linear_to_db(gain_at(e,1000)/signature)<3.3);
    c.eq.enabled=0;
    c.tuning=DSP_TUNING_OFF;
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    CHECK(dsp_linear_to_db(gain_at(e,1000))>3.0);
    memset(gains,0,sizeof(gains));
    gains[5]=6;
    CHECK(dsp_set_sony_eq10(e,1,gains)==DSP_OK);
    c.eq.auto_preamp=1;
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    CHECK(fabs(gain_at(e,1000)-1)<1e-6);
    CHECK(fabs(dsp_linear_to_db(gain_at(e,8000))+6)<0.1);
    dsp_destroy(e);
    return 0;
}

static int autoeq(void) {
    dsp_config c; const char *text="Preamp: -7.2 dB\nFilter 1: ON PK Fc 100 Hz Gain 3 dB Q 1.2\nFilter 2: ON LSC Fc 200 Hz Gain -2 dB Q 0.71\nFilter 3: ON HP Fc 8000 Hz Gain 0 dB Q 0.707\n";
    dsp_config_init(&c); CHECK(dsp_parse_autoeq(text,&c)==DSP_OK); CHECK(c.eq.count==3); CHECK(c.eq.preamp_db==-7.2);
    CHECK(c.eq.filters[0].frequency==100 && c.eq.filters[0].gain_db==3 && c.eq.filters[0].q==1.2);
    CHECK(c.eq.filters[1].type==DSP_LOW_SHELF && c.eq.filters[2].type==DSP_HIGH_PASS);
    CHECK(dsp_parse_ini("[dsp]\npreamp=-2\nbalance=3\ncrossfeed=chu_moy\nreplaygain=album\n",&c)==DSP_OK);
    CHECK(c.balance==3 && c.crossfeed.preset==DSP_CROSS_CHU_MOY && c.replaygain.mode==DSP_RG_ALBUM);
    return 0;
}

static int usb_to_bt_ini(void) {
    static const char *const values[]={"usb_to_bt = 0\n", "usb_to_bt = 1\n",
        "USB_TO_BT = FaLsE ; disable\n", "usb_to_bt = true\n",
        "usb_to_bt = off\n", "usb_to_bt = ON # enable\n"};
    static const char *const mode_ini[]={
        "[dsp]\ntuning=invalid\npreset=unused.txt\nusb_to_bt: OFF ; disable\n",
        "[dsp]\n# usb_to_bt=0\n"
    };
    const char *path="custom_dsp_usb_to_bt_test.ini";
    dsp_config c;
    FILE *f;
    int enabled, result;
    size_t i;
    dsp_config_init(&c);
    CHECK(dsp_parse_ini("bypass=off\n",&c)==DSP_OK && c.usb_to_bt==1);
    for (i=0;i<sizeof(values)/sizeof(*values);++i) {
        CHECK(dsp_parse_ini(values[i],&c)==DSP_OK && c.usb_to_bt==(int)(i%2));
        CHECK(dsp_config_validate(&c)==DSP_OK);
    }
    c.usb_to_bt=2;
    CHECK(dsp_config_validate(&c)==DSP_ERROR);

    for (i=0;i<sizeof(mode_ini)/sizeof(*mode_ini);++i) {
        f=fopen(path,"wb");
        CHECK(f);
        CHECK(fputs(mode_ini[i],f)>=0);
        CHECK(fclose(f)==0);
        result=dsp_read_usb_to_bt(path,&enabled);
        CHECK(remove(path)==0);
        CHECK(result==DSP_OK && enabled==(int)i);
    }
    return 0;
}

static int ldac_24bit_ini(void) {
    dsp_config c, defaults;
    dsp_config_init(&c);
    CHECK(c.ldac_24bit==1);
    CHECK(dsp_parse_ini("bypass=off\n",&c)==DSP_OK && c.ldac_24bit==1);
    defaults=c;
    CHECK(dsp_parse_ini("ldac_24bit = 0\n",&c)==DSP_OK && c.ldac_24bit==0);
    CHECK(dsp_config_validate(&c)==DSP_OK && !dsp_config_equal(&c,&defaults));
    CHECK(dsp_parse_ini("ldac_24bit = 1\n",&c)==DSP_OK && c.ldac_24bit==1);
    CHECK(dsp_config_validate(&c)==DSP_OK && dsp_config_equal(&c,&defaults));
    CHECK(dsp_parse_ini("ldac_24bit = 2\n",&c)==DSP_ERROR);
    c.ldac_24bit=2;
    CHECK(dsp_config_validate(&c)==DSP_ERROR);
    return 0;
}

static int tuning(void) {
    static const char *const keys[]={"TuNiNg=OfF", "tuning=WM1a", "tuning=wM1Z", "tuning=DmPz1"};
    static const double bass_db[]={0.0, 0.8, 1.3, 1.0};
    static const double frequencies[]={85, 105, 55};
    dsp_config c, got;
    dsp_engine *e;
    int mode, i;
    uint32_t bits[]={0x7fc12345, 0x80000000, 0x00000001, 0x3f800000}, copy[4];
    dsp_config_init(&c);
    CHECK(c.tuning==DSP_TUNING_OFF && c.resampler==DSP_RESAMPLER_NEON && c.resampler_phase==DSP_RESAMPLER_LINEAR);
    CHECK(dsp_parse_ini("RESAMPLER=NeOn\nRESAMPLER_PHASE=LinEar\n",&c)==DSP_OK);
    CHECK(c.resampler==DSP_RESAMPLER_NEON && c.resampler_phase==DSP_RESAMPLER_LINEAR);
    CHECK(dsp_parse_ini("resampler=SoXR_Hq\nresampler_phase=Min_Phase\n",&c)==DSP_OK);
    CHECK(c.resampler==DSP_RESAMPLER_SOXR_HQ && c.resampler_phase==DSP_RESAMPLER_MIN_PHASE);
    CHECK(dsp_parse_ini("resampler=SOXR_VHQ\nresampler_phase=LINEAR\n",&c)==DSP_OK);
    CHECK(c.resampler==DSP_RESAMPLER_SOXR_VHQ && c.resampler_phase==DSP_RESAMPLER_LINEAR);
    CHECK(dsp_parse_ini("resampler=invalid\n",&c)==DSP_ERROR);
    CHECK(dsp_parse_ini("resampler_phase=invalid\n",&c)==DSP_ERROR);
    CHECK(dsp_parse_ini("tuning=invalid\n",&c)==DSP_ERROR);

    e=dsp_create(RATE); CHECK(e);
    c.limiter=0;
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    CHECK(dsp_process(e,DSP_FLOAT_LE,bits,copy,2)==DSP_OK);
    CHECK(memcmp(bits,copy,sizeof bits)==0);
    c.eq.auto_preamp=0; c.eq.enabled=0;
    for (mode=0;mode<4;++mode) {
        float in[2*4096], out[2*4096];
        c.eq.auto_preamp=0;
        CHECK(dsp_parse_ini(keys[mode],&c)==DSP_OK && c.tuning==(dsp_tuning_mode)mode);
        CHECK(dsp_set_config(e,&c)==DSP_OK);
        for (i=0;i<4096;++i) { in[2*i]=0.5f; in[2*i+1]=-0.5f; }
        CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,4096)==DSP_OK);
        CHECK(fabs(dsp_linear_to_db(out[8190]*2)-bass_db[mode])<0.005);
        CHECK(out[8191]==-out[8190]);
        if (!mode) continue;
        c.eq.auto_preamp=1;
        CHECK(dsp_set_config(e,&c)==DSP_OK);
        for (i=0;i<4096;++i)
            in[2*i+1]=-(in[2*i]=(float)(0.99999*sin(2*DSP_PI*frequencies[mode-1]*i/RATE)));
        CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,4096)==DSP_OK);
        for (i=0;i<8192;++i) CHECK(fabs(out[i])<1.0f);
    }

    c.eq.auto_preamp=0;
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    {
        double signature=gain_at(e,3200), combined;
        CHECK(dsp_parse_autoeq("Filter 1: ON PK Fc 3200 Hz Gain 3 dB Q 1\n",&c)==DSP_OK);
        c.eq.count=DSP_MAX_BANDS;
        for (i=1;i<DSP_MAX_BANDS;++i) {
            c.eq.filters[i].frequency=3200;
            c.eq.filters[i].gain_db=0.1;
        }
        CHECK(dsp_set_config(e,&c)==DSP_OK);
        combined=gain_at(e,3200);
        CHECK(dsp_get_config(e,&got)==DSP_OK && got.tuning==DSP_TUNING_DMPZ1 &&
              got.eq.count==DSP_MAX_BANDS && got.eq.filters[0].gain_db==3);
        CHECK(fabs(dsp_linear_to_db(combined/signature)-4.5)<0.002);
        {
            int16_t pcm[2*512], rendered[2*512];
            double a=0, b=0;
            for (i=0;i<512;++i) {
                pcm[2*i]=(int16_t)(1600*sin(2*DSP_PI*3200*i/RATE));
                pcm[2*i+1]=-pcm[2*i];
            }
            CHECK(dsp_process(e,DSP_S16_LE,pcm,rendered,512)==DSP_OK);
            for (i=302;i<512;++i) {
                double w=2*DSP_PI*3200*i/RATE;
                a+=rendered[2*i]*sin(w); b+=rendered[2*i]*cos(w);
                CHECK(abs(rendered[2*i]+rendered[2*i+1])<=1);
            }
            CHECK(fabs(2*hypot(a,b)/(210*1600)-combined)<0.002);
        }
    }
    dsp_destroy(e);
    return 0;
}

static int crossfeed(void) {
    dsp_config c; dsp_engine *e; float in[2*FRAMES], out[2*FRAMES]; int i; double a,b,aa,bb;
    dsp_config_init(&c); c.crossfeed.preset=DSP_CROSS_DEFAULT; e=dsp_create(RATE); CHECK(e); CHECK(dsp_set_config(e,&c)==DSP_OK);
    for(i=0;i<FRAMES;++i) { in[2*i]=(float)(0.2*sin(2*3.14159265358979323846*100*i/RATE)); in[2*i+1]=0; }
    CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,FRAMES)==DSP_OK);
    a=b=aa=bb=0;
    for(i=FRAMES/2;i<FRAMES;++i) { double s=sin(2*3.14159265358979323846*100*i/RATE); a+=out[2*i]*s; b+=out[2*i+1]*s; }
    CHECK(b>0.01*FRAMES && a>b && b/a>0.3 && b/a<0.7);
    for(i=0;i<FRAMES;++i) { in[2*i]=(float)(0.2*sin(2*3.14159265358979323846*10000*i/RATE)); in[2*i+1]=0; }
    CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,FRAMES)==DSP_OK);
    for(i=FRAMES/2;i<FRAMES;++i) { double s=sin(2*3.14159265358979323846*10000*i/RATE); aa+=out[2*i]*s; bb+=out[2*i+1]*s; }
    CHECK(fabs(aa/(FRAMES/2)*2/0.2-1)<0.02); CHECK(fabs(bb/aa)<0.1);
    dsp_destroy(e); return 0;
}

static int tags(void) {
    dsp_replaygain_tags t; dsp_replaygain_config c; unsigned char p[2048], x[2048]; size_t n, pos;
    memset(p,0,sizeof(p)); n=vorbis(p,"REPLAYGAIN_TRACK_GAIN=-6 dB","REPLAYGAIN_TRACK_PEAK=0.75");
    memcpy(x,"fLaC",4); x[4]=0x84; x[5]=0; x[6]=(unsigned char)(n>>8); x[7]=(unsigned char)n; memcpy(x+8,p,n);
    CHECK(dsp_parse_tags(&t,x,n+8,"flac")==DSP_OK); CHECK(t.track_gain==-6 && t.track_peak==0.75);
    memset(x,0,sizeof(x)); memcpy(x,"ID3",3); x[3]=3; x[6]=0; x[7]=0; x[8]=0; x[9]=70;
    memcpy(x+10,"TXXX",4); putbe(x+14,60); x[20]=0; strcpy((char *)x+21,"REPLAYGAIN_ALBUM_GAIN"); strcpy((char *)x+43,"-3 dB");
    CHECK(dsp_parse_tags(&t,x,80,"mp3")==DSP_OK); CHECK(t.album_gain==-3);
    memset(x,0,sizeof(x)); memcpy(x,"OpusTags",8); memcpy(x+8,p,n);
    CHECK(dsp_parse_tags(&t,x,n+8,"opus")==DSP_OK); CHECK(t.track_gain==-6);
    memset(x,0,sizeof(x)); memcpy(x,"OggS",4); x[26]=1; x[27]=(unsigned char)(n+8); memcpy(x+28,"OpusTags",8); memcpy(x+36,p,n);
    CHECK(dsp_parse_tags(&t,x,n+36,NULL)==DSP_OK); CHECK(t.track_gain==-6);
    memset(x,0,sizeof(x)); pos=0;
    putbe(x+pos,98); memcpy(x+pos+4,"moov",4); pos+=8;
    putbe(x+pos,90); memcpy(x+pos+4,"udta",4); pos+=8;
    putbe(x+pos,82); memcpy(x+pos+4,"meta",4); pos+=12;
    putbe(x+pos,70); memcpy(x+pos+4,"ilst",4); pos+=8;
    putbe(x+pos,62); memcpy(x+pos+4,"----",4); pos+=8;
    putbe(x+pos,33); memcpy(x+pos+4,"name",4); strcpy((char *)x+pos+12,"REPLAYGAIN_TRACK_GAIN"); pos+=33;
    putbe(x+pos,21); memcpy(x+pos+4,"data",4); strcpy((char *)x+pos+16,"-6 dB");
    CHECK(dsp_parse_tags(&t,x,98,"m4a")==DSP_OK); CHECK(t.track_gain==-6);
    CHECK(dsp_parse_tags(&t,x,98,NULL)==DSP_OK);
    c.mode=DSP_RG_TRACK; c.prevent_clipping=1; c.fallback_db=-2;
    CHECK(fabs(dsp_replaygain_gain(&c,&t)-dsp_db_to_linear(-6))<1e-9);
    t.track_gain=8; t.track_peak=0.5; t.present|=DSP_TAG_TRACK_PEAK; CHECK(fabs(dsp_replaygain_gain(&c,&t)-2)<1e-9);
    c.mode=DSP_RG_ALBUM; t.present=DSP_TAG_ALBUM_GAIN; t.album_gain=-4; CHECK(fabs(dsp_replaygain_gain(&c,&t)-dsp_db_to_linear(-4))<1e-9);
    t.present=0; CHECK(fabs(dsp_replaygain_gain(&c,&t)-dsp_db_to_linear(-2))<1e-9);
    return 0;
}

static int fade(void) {
    dsp_config c; dsp_engine *e=dsp_create(RATE); float in[2*FRAMES], out[2*FRAMES]; int i;
    dsp_config_init(&c); c.manual_preamp_db=-12; CHECK(dsp_set_config(e,&c)==DSP_OK);
    for(i=0;i<FRAMES;++i) in[2*i]=in[2*i+1]=0.5f;
    CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,1)==DSP_OK);
    for(i=0;i<FRAMES;++i) in[2*i]=in[2*i+1]=0.5f;
    CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,FRAMES)==DSP_OK);
    CHECK(dsp_set_bypass(e,1)==DSP_OK); CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,FRAMES)==DSP_OK);
    for(i=1;i<FRAMES;++i) CHECK(fabs(out[2*i]-out[2*i-2])<0.001);
    CHECK(out[2*(RATE/20-1)]==0.5f);
    CHECK(out[2*(RATE/20)]==0.5f);
    CHECK(dsp_set_direct_source(e,1)==DSP_OK); CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,FRAMES)==DSP_OK); CHECK(memcmp(in,out,FRAMES*8)==0);
    CHECK(dsp_set_direct_source(e,0)==DSP_OK); CHECK(dsp_set_native_dsd(e,1)==DSP_OK); CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,FRAMES)==DSP_OK); CHECK(memcmp(in,out,FRAMES*8)==0);
    dsp_destroy(e); return 0;
}

static int rapid_fade(void) {
    dsp_config c; dsp_engine *e=dsp_create(RATE); float in[2]={0.5f,0.5f}, out[2]; int i;
    dsp_config_init(&c); c.manual_preamp_db=-12; CHECK(dsp_set_config(e,&c)==DSP_OK);
    for(i=0;i<1000;++i) CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,1)==DSP_OK);
    c.manual_preamp_db=6; CHECK(dsp_set_config(e,&c)==DSP_OK);
    { float last=out[0]; CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,1)==DSP_OK); CHECK(fabs(out[0]-last)<0.001); }
    dsp_destroy(e); return 0;
}

static int watcher(void) {
    char path[1024]; const char *slash=strrchr(__FILE__,'/'); const char *back=strrchr(__FILE__,'\\'); const char *end=back && (!slash || back>slash) ? back : slash;
    size_t n=end ? (size_t)(end-__FILE__)+1 : 0;
    FILE *f; dsp_config c; dsp_engine *e=dsp_create(RATE); dsp_config_watcher *w;
    CHECK(e); if (n>=sizeof(path)-16) return 1;
    memcpy(path,__FILE__,n); strcpy(path+n,"watch-test.ini");
    f=fopen(path,"w"); CHECK(f); fputs("[DSP]\nbalance=3\n",f); fclose(f);
    w=dsp_config_watch(path,e); CHECK(w); { int r=dsp_config_poll(w); CHECK(r==DSP_OK || r==DSP_NO_CHANGE); } CHECK(dsp_config_poll(w)==DSP_NO_CHANGE);
    CHECK(dsp_get_config(e,&c)==DSP_OK && c.balance==3);
    f=fopen(path,"w"); CHECK(f); fputs("[DSP]\nbalance=-4\n# changed\n",f); fclose(f);
    { int r=dsp_config_poll(w); CHECK(r==DSP_OK || r==DSP_NO_CHANGE); } CHECK(dsp_get_config(e,&c)==DSP_OK && c.balance==-4);
    dsp_config_watch_destroy(w); CHECK(remove(path)==0); dsp_destroy(e); return 0;
}

static int presets(void) {
    const char *ini="dsp-test-preset-select.ini";
    const char *first="dsp-test-First Headphones.txt";
    const char *second="dsp-test-Second Headphones.txt";
    const char *injected[]={"../dsp-test-First Headphones.txt", "..\\dsp-test-First Headphones.txt",
                            "dir/dsp-test-First Headphones.txt", "/dsp-test-First Headphones.txt",
                            "D:headphones.txt", "headphones..txt", "headphones.ini"};
    const char *inline_eq="Preamp: -1 dB\nFilter 1: ON PK Fc 750 Hz Gain 2 dB Q 1.0\n";
    dsp_chain_signal signal={0};
    char json[1024];
    dsp_config c;
    dsp_engine *e=dsp_create(RATE);
    dsp_config_watcher *w;
    FILE *f;
    size_t i;
    CHECK(e);
    f=fopen(first,"w"); CHECK(f);
    fputs("Preamp: -3.5 dB\nFilter 1: ON PK Fc 1000 Hz Gain 3 dB Q 1.0\n",f); fclose(f);
    f=fopen(second,"w"); CHECK(f);
    fputs("Filter 1: ON PK Fc 2500 Hz Gain -2 dB Q 1.0\n",f); fclose(f);
    f=fopen(ini,"w"); CHECK(f);
    fprintf(f,"[dsp]\npreset=%s\neq=off\nbypass=on\nauto_preamp=off\nmanual_preamp=-2\n"
              "crossfeed=jan_meier\nreplaygain=album\nbalance=-2.5\nlimiter=off\n"
              "tuning=wm1z\nresampler=soxr_vhq\nresampler_phase=min_phase\n%s",first,inline_eq);
    fclose(f);
    w=dsp_config_watch(ini,e); CHECK(w);
    CHECK(dsp_config_poll(w)!=DSP_ERROR);
    CHECK(dsp_get_config(e,&c)==DSP_OK && !c.eq.enabled && c.eq.count==1 &&
          c.eq.filters[0].frequency==1000 && c.eq.preamp_db==-3.5 && c.bypass &&
          !c.eq.auto_preamp && c.manual_preamp_db==-2 && c.crossfeed.preset==DSP_CROSS_JAN_MEIER &&
          c.replaygain.mode==DSP_RG_ALBUM && c.balance==-2.5 && !c.limiter &&
          c.tuning==DSP_TUNING_WM1Z && c.resampler==DSP_RESAMPLER_SOXR_VHQ &&
          c.resampler_phase==DSP_RESAMPLER_MIN_PHASE);
    CHECK(dsp_format_chain_json(json,sizeof(json),e,&signal,0)>0 && strstr(json,first));

    f=fopen(ini,"w"); CHECK(f); fprintf(f,"preset=%s\neq=on\n%s",second,inline_eq); fclose(f);
    CHECK(dsp_config_poll(w)!=DSP_ERROR);
    CHECK(dsp_get_config(e,&c)==DSP_OK && c.eq.enabled && c.eq.count==1 &&
          c.eq.filters[0].frequency==2500 && c.eq.preamp_db==0 &&
          c.tuning==DSP_TUNING_OFF && c.resampler==DSP_RESAMPLER_NEON &&
          c.resampler_phase==DSP_RESAMPLER_LINEAR);

    f=fopen(ini,"w"); CHECK(f); fprintf(f,"preset=none\n%s",inline_eq); fclose(f);
    CHECK(dsp_config_poll(w)!=DSP_ERROR);
    CHECK(dsp_get_config(e,&c)==DSP_OK && c.eq.filters[0].frequency==750 && c.eq.preamp_db==-1);
    CHECK(dsp_format_chain_json(json,sizeof(json),e,&signal,0)>0 && strstr(json,"\"preset\":\"\""));
    dsp_config_watch_destroy(w);
    dsp_destroy(e);

    f=fopen(ini,"w"); CHECK(f); fprintf(f,"preset=missing.txt\nbypass=on\n%s",inline_eq); fclose(f);
    CHECK(dsp_parse_config_file(ini,&c)==DSP_OK && c.eq.filters[0].frequency==750 && c.bypass);
    for (i=0;i<sizeof(injected)/sizeof(injected[0]);++i) {
        f=fopen(ini,"w"); CHECK(f); fprintf(f,"preset=%s\nbalance=4\n",injected[i]); fclose(f);
        c.balance=0;
        CHECK(dsp_parse_config_file(ini,&c)==DSP_ERROR && c.balance==0);
    }
    CHECK(remove(first)==0 && remove(second)==0 && remove(ini)==0);
    return 0;
}

static int formats(void) {
    dsp_engine *e=dsp_create(RATE); dsp_config c; int i, f; unsigned char data[128], out[128];
    for(f=DSP_S16_LE;f<=DSP_S24_LE;++f) {
        memset(data,0,sizeof(data)); for(i=0;i<128;++i) data[i]=(unsigned char)(i*17);
        CHECK(dsp_process(e,(dsp_format)f,data,out,8)==DSP_OK);
        CHECK(memcmp(data,out,(f==DSP_S16_LE ? 32 : (f==DSP_S24_3LE ? 48 : 64)))==0);
    }
    dsp_config_init(&c); c.eq.auto_preamp=0; CHECK(dsp_set_config(e,&c)==DSP_OK);
    for(f=DSP_S16_LE;f<=DSP_S24_LE;++f) {
        size_t n=f==DSP_S16_LE ? 2 : (f==DSP_S24_3LE ? 3 : 4);
        memset(data,0,sizeof(data)); for(i=0;i<8;++i) { data[2*i*n]=0x42; data[(2*i+1)*n]=0x23; }
        CHECK(dsp_process(e,(dsp_format)f,data,out,8)==DSP_OK);
        CHECK(memcmp(data,out,16*n)==0);
    }
    dsp_destroy(e); return 0;
}

static int hold_hotkey(void) {
    dsp_hold_gesture gesture={0,0};

    CHECK(!dsp_hold_gesture_update(&gesture,0,0)); /* Already locked at startup. */
    CHECK(!dsp_hold_gesture_update(&gesture,1,100));
    CHECK(!dsp_hold_gesture_update(&gesture,2,200));
    CHECK(!dsp_hold_gesture_update(&gesture,1,250));
    CHECK(!dsp_hold_gesture_update(&gesture,0,1000));
    CHECK(!dsp_hold_gesture_update(&gesture,1,2000));
    CHECK(dsp_hold_gesture_update(&gesture,0,3100));
    CHECK(!dsp_hold_gesture_update(&gesture,0,3101));

    CHECK(!dsp_hold_gesture_update(&gesture,1,4000));
    CHECK(!dsp_hold_gesture_update(&gesture,0,4500));
    CHECK(!dsp_hold_gesture_update(&gesture,1,5000));
    CHECK(!dsp_hold_gesture_update(&gesture,0,7001)); /* A slow gesture never fires. */
    CHECK(!dsp_hold_gesture_update(&gesture,1,8000));
    CHECK(!dsp_hold_gesture_update(&gesture,0,8200));
    CHECK(!dsp_hold_gesture_update(&gesture,1,8400));
    CHECK(dsp_hold_gesture_update(&gesture,0,8600));
    return 0;
}

#ifdef DSP_TEST_ALSA_HOOK
static int wired_alsa(void) {
    struct mock_pcm pcm={{192000,2,10,0,0,0,0},NULL,{0},1,0,0,0,"hw:0,0"};
    struct mock_params params={44100,2,6,0,0,0,0};
    const unsigned char data[8]={0x12,0x34,0x56,0x20,0xab,0xcd,0xef,0xd0};
    void *lib;

    CHECK(snd_pcm_writei(&pcm,data,1)==-ENOSYS);
    lib=dlopen("libasound.so",RTLD_NOW|RTLD_LOCAL);
    CHECK(lib);
    CHECK(!dlsym(RTLD_DEFAULT,"snd_pcm_hw_params_current"));

    CHECK(snd_pcm_writei(&pcm,data,1)==1);
    CHECK(pcm.written_ptr!=data && memcmp(pcm.written,data,8)==0);
    CHECK(snd_pcm_hw_params(&pcm,&params)==0);
    CHECK(snd_pcm_writei(&pcm,data,1)==1);
    CHECK(pcm.written_ptr!=data && memcmp(pcm.written,data,8)==0);
    params.format=48;
    CHECK(snd_pcm_hw_params(&pcm,&params)==0);
    CHECK(snd_pcm_writei(&pcm,data,1)==1);
    CHECK(pcm.written_ptr==data && memcmp(pcm.written,data,8)==0);

    CHECK(snd_pcm_close(&pcm)==0);
    {
        struct mock_pcm play={{48000,2,10,0,0,1536,384},NULL,{0},1,0,0,0,"hw:0,0"};
        struct mock_pcm direct={{48000,2,10,0,0,6144,768},NULL,{0},1,0,0,0,"hw:0,4"};
        struct mock_pcm cap={{48000,2,10,0,0,24000,480},NULL,{0},1,0,1,0,"hw:4,0"};
        struct mock_params hp={48000,2,10,0,0,1536,384};
        unsigned int bt=500000, pt=125000, d_bt=500000, d_pt=125000, cap_bt=500000, cap_pt=10000, dsd_pt=40000;
        CHECK(snd_pcm_hw_params_set_period_time_near(&play,&hp,&pt,NULL)==0 && pt==8000 && hp.period_time==8000);
        CHECK(snd_pcm_hw_params_set_buffer_time_near(&play,&hp,&bt,NULL)==0 && bt==32000 && hp.buffer_time==32000);
        CHECK(snd_pcm_hw_params(&play,&hp)==0);
        CHECK(snd_pcm_sw_params_set_start_threshold(&play,NULL,1536)==0 && play.start_threshold==768);
        CHECK(snd_pcm_hw_params_set_period_time_near(&direct,&hp,&d_pt,NULL)==0 && d_pt==16000 && hp.period_time==16000);
        CHECK(snd_pcm_hw_params_set_buffer_time_near(&direct,&hp,&d_bt,NULL)==0 && d_bt==64000 && hp.buffer_time==64000);
        CHECK(snd_pcm_hw_params_set_buffer_time_near(&cap,&hp,&cap_bt,NULL)==0 && cap_bt==500000);
        CHECK(snd_pcm_hw_params_set_period_time_near(&cap,&hp,&cap_pt,NULL)==0 && cap_pt==4000);
        CHECK(snd_pcm_hw_params_set_period_time_near(&cap,&hp,&dsd_pt,NULL)==0 && dsd_pt==40000);
        CHECK(snd_pcm_close(&play)==0);
    }
    pcm.params.format=10;
    pcm.current_error=-EIO;
    pcm.write_result=-EPIPE;
    CHECK(snd_pcm_writei(&pcm,data,1)==-EPIPE && pcm.written_ptr==data);
    pcm.current_error=0;
    pcm.write_result=0;
    CHECK(snd_pcm_writei(&pcm,data,1)==0 && pcm.written_ptr!=data);
    CHECK(dlclose(lib)==0);
    return 0;
}
#endif

#ifdef DSP_TEST_BT_HOOK
static int a2dp_bt(void) {
    static const char path[]="custom_dsp_bt_test.ini";
    static struct mock_bt_state sink;
    static uint8_t input[UINT16_MAX-3], expected[sizeof(input)];
    static uint8_t input_s32[6144*8], expected_s32[sizeof(input_s32)];
    dsp_engine *reference;
    dsp_config c;
    FILE *f;
    size_t i;
#ifdef __linux__
    void *lib, *symbol;
    void (*bind)(struct mock_bt_state *);
#endif

    CHECK(BtMwAvSrcRequestSendData(4,input)==1);
    CHECK(BtMwAvSrcRequestSetSoundStatus(44100,2,7)==1);
#ifdef __linux__
    lib=dlopen("libBtMw.so",RTLD_NOW|RTLD_LOCAL);
    CHECK(lib);
    symbol=dlsym(lib,"mock_bt_bind");
    CHECK(symbol);
    memcpy(&bind,&symbol,sizeof(bind));
    bind(&sink);
    CHECK(setenv("CUSTOM_DSP_CONFIG",path,1)==0);
#else
    mock_bt_bind(&sink);
    CHECK(_putenv("CUSTOM_DSP_CONFIG=custom_dsp_bt_test.ini")==0);
#endif
    f=fopen(path,"wb"); CHECK(f);
    fputs("[DSP]\nmanual_preamp=-6\nauto_preamp=off\n"
          "resampler=soxr_hq\nresampler_phase=min_phase\n"
          "Filter 1: ON LP Fc 1200 Hz Gain 0 dB Q 0.7\n",f);
    CHECK(fclose(f)==0);
    for (i=0;i<sizeof(input)/4;++i) {
        uint16_t s=(uint16_t)(int16_t)(16000*sin(2*DSP_PI*i/96));
        input[4*i]=input[4*i+2]=(uint8_t)s;
        input[4*i+1]=input[4*i+3]=(uint8_t)(s>>8);
    }

    CHECK(BtMwAvSrcRequestSetSoundStatus(44100,2,7)==0);
    CHECK(sink.rate==44100 && sink.channels==2 && sink.codec==7);
    sink.append=1;
    CHECK(BtMwAvSrcRequestSendData(sizeof(input),input)==0);
    CHECK(dsp_hook_get_resampler_mode()==DSP_RESAMPLER_SOXR_HQ);
    CHECK(dsp_hook_get_resampler_phase()==DSP_RESAMPLER_MIN_PHASE);
    CHECK(sink.sends==8 && sink.length==sizeof(input)%8192);
    CHECK(sink.written_length==sizeof(input));
    CHECK(memcmp(sink.written,input,sizeof(input))!=0);
    sink.append=0;
    CHECK(BtMwAvSrcRequestSetSoundStatus(48000,1,6)==0);
    CHECK(BtMwAvSrcRequestSendData(8192,input)==0);
    CHECK(sink.input==input && memcmp(sink.written,input,8192)==0);
    CHECK(BtMwAvSrcRequestSetSoundStatus(32000,2,5)==0);
    CHECK(BtMwAvSrcRequestSendData(8192,input)==0 && sink.input==input);
    CHECK(BtMwAvSrcRequestSetSoundStatus(96000,2,4)==0);
    CHECK(sink.rate==96000 && sink.channels==2 && sink.codec==4);
    CHECK(BtMwAvSrcRequestSendData(8191,input)==0 && sink.input==input);
    CHECK(BtMwAvSrcRequestSendData(4,NULL)==0 && sink.input==NULL);

    reference=dsp_create(96000); CHECK(reference);
    dsp_config_init(&c);
    CHECK(dsp_parse_config_file(path,&c)==DSP_OK);
    CHECK(dsp_set_config(reference,&c)==DSP_OK);
    CHECK(dsp_process(reference,DSP_S16_LE,input,expected,sizeof(input)/4)==DSP_OK);
    dsp_destroy(reference);
    sink.append=1;
    sink.written_length=0;
    CHECK(BtMwAvSrcRequestSendData(sizeof(input),input)==0);
    CHECK(sink.written_length==sizeof(input));
    /* A rate change can crossfade; compare complete chunks after it settles. */
    i=3*8192;
    CHECK(memcmp(sink.written+i,expected+i,sizeof(input)-i)==0);
    sink.sends=0;
    sink.written_length=0;
    sink.result=-7;
    CHECK(BtMwAvSrcRequestSendData(sizeof(input),input)==-7);
    CHECK(sink.sends==1 && sink.length==8192);

    for (i=0;i<sizeof(input_s32);i+=8) {
        put32(input_s32+i,0x23456789u);
        put32(input_s32+i+4,0xcba98765u);
    }
    reference=dsp_create(96000); CHECK(reference);
    CHECK(dsp_set_config(reference,&c)==DSP_OK);
    CHECK(dsp_process(reference,DSP_S32_LE,input_s32,expected_s32,sizeof(input_s32)/8)==DSP_OK);
    dsp_destroy(reference);
    CHECK(dsp_a2dp_write(DSP_S32_LE,96000,input_s32,sink.written,sizeof(input_s32)/8)==DSP_OK);
    i=sizeof(input_s32)-8;
    CHECK(memcmp(sink.written+i,expected_s32+i,8)==0);
    CHECK(memcmp(sink.written+i,input_s32+i,8)!=0);

#ifdef __linux__
    f=fopen("custom_dsp_bt_test.next","wb"); CHECK(f);
    fputs("[DSP]\nbypass=on\n",f);
    CHECK(fclose(f)==0);
    CHECK(rename("custom_dsp_bt_test.next",path)==0);
    sink.result=0;
    for (i=0;i<40;++i) {
        sink.written_length=0;
        CHECK(BtMwAvSrcRequestSendData(sizeof(input),input)==0);
        if (memcmp(sink.written,input,sizeof(input))==0) break;
        usleep(25000);
    }
    CHECK(i<40);
    CHECK(dlclose(lib)==0);
#endif
    CHECK(remove(path)==0);
    return 0;
}

static int a2dp_bt_repeated_status_no_glitch(void) {
    static struct mock_bt_state sink;
    static uint8_t pkt0[8192], pkt1[8192], out_with_status[8192];
    size_t i;
    int16_t prev_l, first_l;
#ifdef __linux__
    void *lib, *symbol;
    void (*bind)(struct mock_bt_state *);

    lib=dlopen("libBtMw.so",RTLD_NOW|RTLD_LOCAL);
    CHECK(lib);
    symbol=dlsym(lib,"mock_bt_bind");
    CHECK(symbol);
    memcpy(&bind,&symbol,sizeof(bind));
    bind(&sink);
#else
    mock_bt_bind(&sink);
#endif
    for (i=0;i<4096;++i) {
        int16_t s=(int16_t)(12000.0*sin(2.0*DSP_PI*1000.0*(double)i/96000.0));
        if (i<2048) {
            pkt0[4*i]=pkt0[4*i+2]=(uint8_t)(uint16_t)s;
            pkt0[4*i+1]=pkt0[4*i+3]=(uint8_t)((uint16_t)s>>8);
        } else {
            size_t j=i-2048;
            pkt1[4*j]=pkt1[4*j+2]=(uint8_t)(uint16_t)s;
            pkt1[4*j+1]=pkt1[4*j+3]=(uint8_t)((uint16_t)s>>8);
        }
    }

    /* Repeated SetSoundStatus with same rate must not reset or crossfade */
    CHECK(BtMwAvSrcRequestSetSoundStatus(96000,2,4)==0);
    CHECK(BtMwAvSrcRequestSendData(8192,pkt0)==0);
    CHECK(sink.length==8192);
    prev_l=(int16_t)((uint16_t)sink.written[8188]|((uint16_t)sink.written[8189]<<8));
    CHECK(BtMwAvSrcRequestSetSoundStatus(96000,2,4)==0);
    CHECK(BtMwAvSrcRequestSetSoundStatus(96000,2,4)==0);
    CHECK(BtMwAvSrcRequestSendData(8192,pkt1)==0);
    CHECK(sink.length==8192);
    first_l=(int16_t)((uint16_t)sink.written[0]|((uint16_t)sink.written[1]<<8));
    memcpy(out_with_status,sink.written,8192);
    CHECK(abs((int)first_l-(int)prev_l)<1000);

    /* Same sequence without repeated SetSoundStatus must match identically */
    CHECK(BtMwAvSrcRequestSendData(8192,pkt0)==0);
    CHECK(BtMwAvSrcRequestSendData(8192,pkt1)==0);
    CHECK(memcmp(sink.written,out_with_status,8192)==0);
#ifdef __linux__
    CHECK(dlclose(lib)==0);
#endif
    return 0;
}
#endif

static int peq16_bs2b_limiter_stress(void) {
    dsp_config c; dsp_engine *e=dsp_create(96000);
    static int16_t in16[2*9600], out16[2*9600];
    static float inf[2*9600], outf[2*9600];
    int i, rep;
    CHECK(e);
    dsp_config_init(&c);
    c.bypass=0; c.limiter=1; c.crossfeed.preset=DSP_CROSS_DEFAULT;
    c.eq.enabled=1; c.eq.auto_preamp=1; c.eq.count=DSP_MAX_BANDS;
    for (i=0;i<DSP_MAX_BANDS;++i) {
        dsp_filter_init(&c.eq.filters[i]);
        c.eq.filters[i].frequency=40.0*pow(1.45,(double)i);
        c.eq.filters[i].gain_db=(i%2==0) ? 4.5 : -3.5;
        c.eq.filters[i].q=1.4;
    }
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    for (i=0;i<9600;++i) {
        double v=0.7*sin(2.0*DSP_PI*997.0*(double)i/96000.0)+0.25*sin(2.0*DSP_PI*120.0*(double)i/96000.0);
        in16[2*i]=in16[2*i+1]=(int16_t)(v*32767.0);
        inf[2*i]=inf[2*i+1]=(float)v;
    }
    for (rep=0;rep<10;++rep) {
        CHECK(dsp_process(e,DSP_S16_LE,in16,out16,9600)==DSP_OK);
    }
    for (i=0;i<2*9600;++i) {
        CHECK(out16[i]>=-32768 && out16[i]<=32767);
    }
    CHECK(dsp_process(e,DSP_FLOAT_LE,inf,outf,9600)==DSP_OK);
    for (i=0;i<2*9600;++i) {
        CHECK(isfinite(outf[i]) && fabs(outf[i])<=1.0f);
    }
    dsp_destroy(e);
    return 0;
}

static int unity_passthrough(void) {
    dsp_config c; dsp_engine *e=dsp_create(RATE);
    unsigned char in[128], out[128];
    int f, i;
    CHECK(e);
    dsp_config_init(&c);
    c.bypass=0; c.limiter=1; c.eq.enabled=0; c.crossfeed.preset=DSP_CROSS_OFF;
    c.replaygain.mode=DSP_RG_OFF; c.manual_preamp_db=0; c.balance=0;
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    {
        float warmup_in[2*4096], warmup_out[2*4096];
        memset(warmup_in,0,sizeof(warmup_in));
        CHECK(dsp_process(e,DSP_FLOAT_LE,warmup_in,warmup_out,4096)==DSP_OK);
    }
    for (f=DSP_S16_LE;f<=DSP_S24_LE;++f) {
        size_t bytes=16*(f==DSP_S16_LE ? 2 : (f==DSP_S24_3LE ? 3 : 4));
        for (i=0;i<(int)bytes;++i) in[i]=(unsigned char)(0xA5^(i*29));
        CHECK(dsp_process(e,(dsp_format)f,in,out,8)==DSP_OK);
        CHECK(memcmp(in,out,bytes)==0);
    }
    CHECK(dsp_set_sample_rate(e,96000)==DSP_OK);
    CHECK(dsp_process(e,DSP_S24_LE,in,out,8)==DSP_OK);
    CHECK(memcmp(in,out,64)==0);
    c.eq.enabled=1; c.eq.auto_preamp=0; c.eq.preamp_db=0; c.eq.count=1; c.eq.filters[0].enabled=0;
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    for (i=0;i<64;++i) in[i]=(unsigned char)(0x5A^(i*13));
    CHECK(dsp_process(e,DSP_S32_LE,in,out,8)==DSP_OK);
    CHECK(memcmp(in,out,64)==0);
    dsp_destroy(e);
    return 0;
}

static int s24_in_s32(void) {
    enum { SAMPLES=8192 };
    unsigned char in[SAMPLES*4], out[SAMPLES*4];
    dsp_engine *e=dsp_create(RATE);
    dsp_config c;
    int i, positive=0, negative=0;
    CHECK(e);
    dsp_config_init(&c);
    c.manual_preamp_db=20*log10(0.5);
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    for (i=0;i<SAMPLES;i+=2) {
        put32(in+4*i,UINT32_C(0x12800000));
        put32(in+4*(i+1),UINT32_C(0xab400000));
    }
    CHECK(dsp_process(e,DSP_S24_LE,in,out,SAMPLES/2)==DSP_OK);
    CHECK(memcmp(out+sizeof(out)-8,"\x00\x00\xc0\xff\x00\x00\x20\x00",8)==0);
    CHECK(dsp_set_bypass(e,1)==DSP_OK);
    CHECK(dsp_process(e,DSP_S24_LE,in,out,SAMPLES/2)==DSP_OK);
    CHECK(dsp_process(e,DSP_S24_LE,in,out,SAMPLES/2)==DSP_OK);
    CHECK(memcmp(out,in,sizeof(in))==0);

    c.manual_preamp_db=0; c.limiter=0; c.eq.enabled=1; c.eq.auto_preamp=0; c.eq.count=1;
    dsp_filter_init(&c.eq.filters[0]);
    c.eq.filters[0].frequency=1000; c.eq.filters[0].gain_db=12;
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    for (i=0;i<SAMPLES;i+=2) {
        uint32_t v=(uint32_t)(int32_t)(6291456*sin(2*DSP_PI*(i/2)/48));
        put32(in+4*i,v);
        put32(in+4*(i+1),v);
    }
    CHECK(dsp_process(e,DSP_S24_LE,in,out,SAMPLES/2)==DSP_OK);
    for (i=0;i<SAMPLES;++i) {
        const unsigned char *p=out+4*i;
        CHECK(p[3]==(p[2]&0x80 ? 0xff : 0));
        if (memcmp(p,"\xff\xff\x7f\x00",4)==0) positive=1;
        if (memcmp(p,"\x00\x00\x80\xff",4)==0) negative=1;
    }
    CHECK(positive && negative);
    dsp_destroy(e);
    return 0;
}

static int limiter_transparency_and_clamp(void) {
    dsp_config c; dsp_engine *e=dsp_create(RATE);
    float in[2*FRAMES], out[2*FRAMES];
    int i;
    CHECK(e);
    dsp_config_init(&c);
    c.bypass=0; c.limiter=1; c.eq.enabled=1; c.eq.auto_preamp=0; c.eq.count=1;
    c.eq.filters[0].enabled=1; c.eq.filters[0].type=DSP_PEAK;
    c.eq.filters[0].frequency=1000; c.eq.filters[0].gain_db=0; c.eq.filters[0].q=1.0;
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    for (i=0;i<FRAMES;++i) {
        float s=(float)(0.9999*sin(2*DSP_PI*1000.0*i/RATE));
        in[2*i]=s; in[2*i+1]=s;
    }
    CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,FRAMES)==DSP_OK);
    for (i=RATE/10;i<FRAMES;++i) {
        CHECK(isfinite(out[2*i]) && isfinite(out[2*i+1]));
        CHECK(fabs(out[2*i]-in[2*i])<1e-5);
        CHECK(fabs(out[2*i+1]-in[2*i+1])<1e-5);
    }
    c.manual_preamp_db=6.0;
    CHECK(dsp_set_config(e,&c)==DSP_OK);
    CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,FRAMES)==DSP_OK);
    for (i=0;i<FRAMES*2;++i) {
        CHECK(isfinite(out[i]));
        CHECK(fabs(out[i])<=1.0f);
    }
    dsp_destroy(e);
    return 0;
}

static int shelf_high_q(void) {
    dsp_filter_type types[2]={DSP_LOW_SHELF,DSP_HIGH_SHELF};
    int t, i;
    for (t=0;t<2;++t) {
        dsp_biquad b; dsp_config c; dsp_engine *e;
        float in[2*4096], out[2*4096];
        dsp_filter f;
        dsp_filter_init(&f);
        f.type=types[t]; f.frequency=1000; f.gain_db=24.0; f.q=2.0;
        CHECK(dsp_biquad_design(&b,&f,RATE)==DSP_OK);
        CHECK(isfinite(b.b0) && isfinite(b.b1) && isfinite(b.b2) && isfinite(b.a1) && isfinite(b.a2));
        dsp_config_init(&c); c.bypass=0; c.eq.auto_preamp=0; c.eq.count=1; c.eq.filters[0]=f;
        e=dsp_create(RATE); CHECK(e); CHECK(dsp_set_config(e,&c)==DSP_OK);
        for (i=0;i<4096;++i) { in[2*i]=in[2*i+1]=(float)(0.05*sin(2*DSP_PI*1000.0*i/RATE)); }
        CHECK(dsp_process(e,DSP_FLOAT_LE,in,out,4096)==DSP_OK);
        for (i=0;i<2*4096;++i) CHECK(isfinite(out[i]));
        CHECK(fabs(out[2*4095])>0.0);
        dsp_destroy(e);
    }
    return 0;
}

static int32_t srconv_load(const void *src, void *planes, int32_t channels, int32_t n)
{
    const float *pcm = src;
    float *const *dst = planes;
    int32_t i, ch;
    for (i = 0; i < n; ++i)
        for (ch = 0; ch < channels; ++ch)
            dst[ch][i] = pcm[i * channels + ch];
    return n;
}

static int32_t srconv_store(const void *planes, void *dst, int32_t channels, int32_t n)
{
    float *const *src = planes;
    float *pcm = dst;
    int32_t i, ch;
    for (i = 0; i < n; ++i)
        for (ch = 0; ch < channels; ++ch)
            pcm[i * channels + ch] = src[ch][i];
    return n;
}

#if defined(HAVE_LIBSOXR) && defined(DSP_TEST_SRCONV)
static int srconv_soxr(void)
{
    enum { CHUNK=256, CAP=279, CHUNKS=32, TOTAL=8916 };
    static const double tones[2]={1000, 1700};
    float input[2*CHUNK], in[2][CHUNK], out[2][CAP], output[2*CAP+2];
    float converted[2*TOTAL];
    int mode, phase;
    for (mode=DSP_RESAMPLER_SOXR_HQ;mode<=DSP_RESAMPLER_SOXR_VHQ;++mode)
    for (phase=DSP_RESAMPLER_LINEAR;phase<=DSP_RESAMPLER_MIN_PHASE;++phase) {
        struct srconv_state s={0};
        int j, k, ch, total=0;
        s.has_handle=s.initialized=1;
        s.channels=2; s.input_rate=44100; s.output_rate=48000;
        s.max_frames=CHUNK; s.load=srconv_load; s.store=srconv_store;
        for (ch=0;ch<2;++ch) { s.input[ch]=in[ch]; s.output[ch]=out[ch]; }
        srconv_set_test_mode(mode,phase);
        for (j=0;j<CHUNKS+TOTAL/CAP+2;++j) {
            int32_t produced=-1;
            int frames=j<CHUNKS ? CHUNK : 0;
            for (k=0;k<frames;++k) for (ch=0;ch<2;++ch)
                input[2*k+ch]=(float)(0.6*sin(2*DSP_PI*tones[ch]*(j*CHUNK+k)/44100));
            output[2*CAP]=output[2*CAP+1]=12;
            CHECK(SRConv_RateConvert(frames ? input : NULL,output,frames,&produced,&s)==0);
            CHECK(produced>=0 && produced<=CAP && produced+total<=TOTAL);
            CHECK(output[2*CAP]==12 && output[2*CAP+1]==12);
            memcpy(converted+2*total,output,2*produced*sizeof(float));
            total+=produced;
            if (!frames && !produced) break;
        }
        CHECK(total==TOTAL && j<CHUNKS+TOTAL/CAP+2);
        for (ch=0;ch<2;++ch) {
            double a=0, b=0, power=0;
            for (k=0;k<total;++k) CHECK(fabs(converted[2*k+ch])<0.7);
            /* Project the steady portion onto the expected tone, independent of phase. */
            for (k=2160;k<6960;++k) {
                double v=converted[2*k+ch], w=2*DSP_PI*tones[ch]*k/48000;
                a+=v*sin(w); b+=v*cos(w); power+=v*v;
            }
            CHECK(fabs(2*hypot(a,b)/4800-0.6)<0.001);
            CHECK(2*(a*a+b*b)/(4800*power)>0.99999);
        }
    }
    srconv_set_test_mode(-1,DSP_RESAMPLER_LINEAR);
    return 0;
}
#endif

static float sony_scalar_reference(const float *pcm, const float *h, int chs, int taps)
{
    int block, j;
    float result = 0;
    for (block = 0; block < taps; block += 8) {
        volatile float first = pcm[-(block + 1) * chs] * h[block + 1];
        float accum = fmaf(pcm[-block * chs], h[block], first);
        for (j = 2; j < 8; ++j)
            accum = fmaf(pcm[-(block + j) * chs], h[block + j], accum);
        result += accum;
    }
    return result;
}

static int srconv_equivalence(void)
{
    static const int ratios[][4] = {
        {44100,48000,160,147}, {48000,44100,147,160},
        {44100,96000,320,147}, {96000,44100,147,320}
    };
    static const int chunks[] = {33,29,17,1};
    static const int nominal_taps[] = {7,8,11,17};
    enum { PHASES = 320, ROW = 24, MAX_INPUT = 33, MAX_OUTPUT = 80, TOTAL = 80 };
    float forward[PHASES][ROW], reverse[PHASES][ROW];
    const float *fp[PHASES], *rp[PHASES];
    float pcm[2 * (ROW + TOTAL)], actual[2][2 * MAX_OUTPUT];
    size_t r, t, b;
    int chs, p, k, i, ch, neon;
    double max_error = 0;

    for (r = 0; r < sizeof ratios / sizeof ratios[0]; ++r)
    for (t = 0; t < sizeof nominal_taps / sizeof nominal_taps[0]; ++t)
    for (chs = 1; chs <= 2; ++chs) {
        float delay[2][2][ROW + MAX_INPUT], filtered[2][2][MAX_OUTPUT];
        struct srconv_state s[2] = {{0}};
        int taps = (nominal_taps[t] + 7) & ~7;
        int up = ratios[r][2], down = ratios[r][3];
        int cursor = up - 1, start = 0;
        for (i = 0; i < (ROW + TOTAL) * chs; ++i)
            pcm[i] = (float)(sin(0.39 * i) * 0.71 + cos(0.57 * i) * 0.13);
        for (p = 0; p < up; ++p) {
            fp[p] = forward[p];
            rp[p] = reverse[p];
            for (k = 0; k < taps; ++k) {
                float h = k < nominal_taps[t] ? (float)(0.1 * cos(0.91 * k + 0.13 * p)) : 0;
                forward[p][k] = reverse[up - 1 - p][taps - 1 - k] = h;
            }
        }
        for (neon = 0; neon <= 1; ++neon) {
            s[neon].has_handle = s[neon].initialized = 1;
            s[neon].channels = chs;
            s[neon].input_rate = ratios[r][0]; s[neon].output_rate = ratios[r][1];
            s[neon].up = up; s[neon].down = down; s[neon].phase = cursor;
            s[neon].max_frames = MAX_INPUT; s[neon].half_length = taps * up / 2;
            s[neon].taps = s[neon].history = taps;
            s[neon].load = srconv_load; s[neon].store = srconv_store;
            s[neon].forward = fp; s[neon].reverse = rp; s[neon].neon = neon;
            for (ch = 0; ch < chs; ++ch) {
                s[neon].delay[ch] = delay[neon][ch];
                s[neon].input[ch] = delay[neon][ch] + taps;
                s[neon].output[ch] = filtered[neon][ch];
                for (i = 0; i < taps; ++i)
                    delay[neon][ch][i] = pcm[(ROW - taps + i) * chs + ch];
            }
        }
        for (b = 0; b < sizeof chunks / sizeof chunks[0]; ++b) {
            int n = chunks[b], count = 0, pos;
            const float *input = pcm + (ROW + start) * chs;
            int err = (n <= taps / 2 && cursor > (start + n) * up) ? -106 : 0;
            for (neon = 0; neon <= 1; ++neon) {
                int32_t produced = -1;
                CHECK(SRConv_RateConvert(input, actual[neon], n, &produced, &s[neon]) == err);
                if (err)
                    CHECK(produced == -1);
                else {
                    if (neon)
                        CHECK(produced == count);
                    count = produced;
                }
            }
            if (err)
                continue;
            for (pos = 0; cursor < (start + n) * up; cursor += down, ++pos) {
                CHECK(pos < count);
                for (ch = 0; ch < chs; ++ch) {
                    float ref = sony_scalar_reference(pcm + (ROW + cursor / up) * chs + ch,
                                                      forward[cursor % up], chs, taps);
                    double error = fabs((double)actual[1][pos * chs + ch] - ref);
                    CHECK(actual[0][pos * chs + ch] == ref);
                    CHECK(error < 1e-6);
                    if (error > max_error)
                        max_error = error;
                }
            }
            CHECK(pos == count);
            start += n;
            for (neon = 0; neon <= 1; ++neon) {
                CHECK(s[neon].phase == cursor - start * up);
                for (ch = 0; ch < chs; ++ch)
                    for (i = 0; i < taps; ++i)
                        CHECK(delay[neon][ch][i] == pcm[(ROW + start - taps + i) * chs + ch]);
            }
        }
    }
    printf("SRConv max absolute error: %.9g\n", max_error);
    return 0;
}

static int32_t srconv_loaded(const void *src, void *planes, int32_t channels, int32_t n)
{
    (void)src; (void)planes; (void)channels;
    return n;
}

static int chain_json(void)
{
    const char *expected=
        "{\"active\":true,\"updated_ms\":10001,\"route\":\"USB DAC\",\"bt_codec\":\"\",\"usb_in\":false,"
        "\"sample_rate\":48000,\"format\":\"S24_LE\",\"channels\":2,\"bit_perfect\":false,"
        "\"dsp_path\":\"64-bit Biquad\",\"src_active\":true,\"src_in_rate\":32000,\"src_out_rate\":48000,"
        "\"src_engine\":\"libsoxr HQ\",\"src_phase\":\"Min Phase\",\"bypass\":false,\"eq_enabled\":true,"
        "\"eq_bands\":1,\"preset\":\"A\\\"B\\\\C\\u000a.txt\",\"tuning\":\"WM1A\",\"tuning_bands\":2,"
        "\"auto_preamp\":false,\"preamp_db\":-3.2,\"manual_preamp_db\":-0.8,\"effective_gain_db\":-4,"
        "\"crossfeed\":\"Jan Meier\",\"crossfeed_cutoff_hz\":650,\"crossfeed_feed_db\":9.5,"
        "\"replaygain\":\"Track\",\"balance_db\":0,\"limiter\":true,"
        "\"sys_seen\":false,\"sys_direct_source\":false,\"sys_clearaudio\":false,"
        "\"sys_eq_enabled\":false,\"sys_eq_type\":\"Off\","
        "\"sys_eq10_db\":[0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0],\"sys_dsee\":\"Off\","
        "\"sys_dc_phase\":\"Off\",\"sys_dyn_norm\":false,\"sys_vinyl\":\"Off\",\"sys_vpt\":\"Off\","
        "\"sys_effects_disabled\":false,\"sys_last_param\":\"\"}\n";
    dsp_chain_signal s={0};
    dsp_config c;
    dsp_engine *e=dsp_create(RATE);
    char json[1024];
    CHECK(e);
    dsp_config_init(&c);
    c.eq.count=1;
    c.eq.auto_preamp=0;
    c.eq.preamp_db=-3.2;
    c.manual_preamp_db=-0.8;
    c.tuning=DSP_TUNING_WM1A;
    c.crossfeed.preset=DSP_CROSS_JAN_MEIER;
    CHECK(dsp_config_write_preset(e,&c,"A\"B\\C\n.txt")==DSP_OK);
    s.route=DSP_CHAIN_USB;
    s.format=DSP_S24_LE;
    s.sample_rate=RATE;
    s.channels=2;
    s.last_audio_ms=10001;
    s.src_last_ms=10000;
    s.src_in_rate=32000;
    s.src_out_rate=RATE;
    s.src_engine=DSP_RESAMPLER_SOXR_HQ;
    s.src_phase=DSP_RESAMPLER_MIN_PHASE;
    CHECK(dsp_format_chain_json(json,sizeof(json),e,&s,10100)==(int)strlen(expected));
    CHECK(strcmp(json,expected)==0);
    CHECK(dsp_format_chain_json(json,32,e,&s,10100)==DSP_ERROR);
    CHECK(dsp_format_chain_json(json,sizeof(json),e,&s,13001)>0);
    CHECK(strstr(json,"\"active\":false") && strstr(json,"\"route\":\"Idle\"") &&
          strstr(json,"\"src_active\":false"));
    s.path=DSP_CHAIN_DSD_PATH;
    s.format=DSP_CHAIN_DSD;
    CHECK(dsp_format_chain_json(json,sizeof(json),e,&s,10100)>0);
    CHECK(strstr(json,"\"format\":\"DSD_U32_LE\"") && strstr(json,"\"bit_perfect\":true") &&
          strstr(json,"\"dsp_path\":\"DSD Passthrough\"") && strstr(json,"\"src_active\":false"));
    s.route=DSP_CHAIN_BT;
    s.path=DSP_CHAIN_NEON;
    s.format=DSP_S16_LE;
    s.bt_codec=7;
    s.src_last_ms=0;
    s.usb_in=1;
    CHECK(dsp_format_chain_json(json,sizeof(json),e,&s,10100)>0);
    CHECK(strstr(json,"\"route\":\"Bluetooth A2DP\"") && strstr(json,"\"bt_codec\":\"aptX HD\"") &&
          strstr(json,"\"usb_in\":true"));
    s.route=DSP_CHAIN_WIRED;
    s.path=DSP_CHAIN_DOUBLE;
    s.format=DSP_S32_LE;
    s.sample_rate=192000;
    s.src_in_rate=192000;
    s.src_out_rate=96000;
    s.src_last_ms=10000;
    CHECK(dsp_format_chain_json(json,sizeof(json),e,&s,10100)>0);
    CHECK(strstr(json,"\"src_active\":true,\"src_in_rate\":384000,\"src_out_rate\":192000"));
    s.sample_rate=176400;
    s.src_in_rate=176400;
    s.src_out_rate=88200;
    CHECK(dsp_format_chain_json(json,sizeof(json),e,&s,10100)>0);
    CHECK(strstr(json,"\"src_active\":true,\"src_in_rate\":352800,\"src_out_rate\":176400"));
    s.sample_rate=96000;
    s.src_in_rate=192000;
    s.src_out_rate=96000;
    CHECK(dsp_format_chain_json(json,sizeof(json),e,&s,10100)>0);
    CHECK(strstr(json,"\"src_active\":true,\"src_in_rate\":192000,\"src_out_rate\":96000"));
    dsp_destroy(e);
    return 0;
}

static int sony_system_dsp(void) {
    static const struct { const char *param, *json; } cases[]={
        {"filter::master:set:SourceDirect:mode=ON", "\"sys_direct_source\":true"},
        {"sourcedirect,0", "\"sys_direct_source\":false"},
        {"CLEARAUDIOPLUS = 1", "\"sys_clearaudio\":true"},
        {"clearaudioplus:off", "\"sys_clearaudio\":false"},
        {"eq10band:mode=on", "\"sys_eq_enabled\":true,\"sys_eq_type\":\"10-Band EQ\""},
        {"eq10band,band=1,value=6", "\"sys_eq10_db\":[0.0,3.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0]"},
        {"eq10band,value=-3,band=8;eq10band,band=1,value=21;eq10band,band=10,value=0",
            "\"sys_eq10_db\":[0.0,3.0,0.0,0.0,0.0,0.0,0.0,0.0,-1.5,0.0]"},
        {"eq10band:gain=0", "\"sys_eq_enabled\":true,\"sys_eq_type\":\"10-Band EQ\""},
        {"selectusingeq=eq6band", "\"sys_eq_enabled\":true,\"sys_eq_type\":\"6-Band EQ\""},
        {"eqtone:on", "\"sys_eq_enabled\":true,\"sys_eq_type\":\"Tone Control\""},
        {"eqtone=off", "\"sys_eq_enabled\":false,\"sys_eq_type\":\"Tone Control\""},
        {"selectusingeq:mode=1", "\"sys_eq_enabled\":true,\"sys_eq_type\":\"Tone Control\""},
        {"dseeai=1", "\"sys_dsee\":\"DSEE AI\""},
        {"dseeai=0", "\"sys_dsee\":\"Off\""},
        {"dseehxlegacy:mode=1", "\"sys_dsee\":\"DSEE HX\""},
        {"dseehxcustom:mode=0", "\"sys_dsee\":\"DSEE HX (Standard)\""},
        {"dseehxcustom:on,type=1", "\"sys_dsee\":\"DSEE HX (Female)\""},
        {"dseehxcustom:preset=2", "\"sys_dsee\":\"DSEE HX (Male)\""},
        {"dseehxcustom:mode=percussion", "\"sys_dsee\":\"DSEE HX (Percussion)\""},
        {"dseehxcustom:type=Strings", "\"sys_dsee\":\"DSEE HX (Strings)\""},
        {"dseehxcustom:off", "\"sys_dsee\":\"Off\""},
        {"dseehxlegacy:on", "\"sys_dsee\":\"DSEE HX\""},
        {"filter::master:set:dcphaselinear:filtertype=3", "\"sys_dc_phase\":\"Off\""},
        {"dcphaselinear:on", "\"sys_dc_phase\":\"Type A High\""},
        {"dcphaselinear:off", "\"sys_dc_phase\":\"Off\""},
        {"dcphaselinear:type=1", "\"sys_dc_phase\":\"Off\""},
        {"dcphaselinear:on", "\"sys_dc_phase\":\"Type A Low\""},
        {"dcphaselinear:filtertype=6", "\"sys_dc_phase\":\"Type B High\""},
        {"dcphaselinear:filtertype=7", "\"sys_dc_phase\":\"Type C Low\""},
        {"dcphaselinear:filtertype=9", "\"sys_dc_phase\":\"Type C High\""},
        {"dcphaselinear:filtertype=0", "\"sys_dc_phase\":\"Type C High\""},
        {"dynamicnormalizer:mode=1", "\"sys_dyn_norm\":true"},
        {"dynamicnormalizer:off", "\"sys_dyn_norm\":false"},
        {"vinylizer:on", "\"sys_vinyl\":\"On\""},
        {"vinylizer;type=1", "\"sys_vinyl\":\"Standard\""},
        {"vinylizer;type=2", "\"sys_vinyl\":\"Arm\""},
        {"vinylizer;type=3", "\"sys_vinyl\":\"Turntable\""},
        {"vinylizer;type=4", "\"sys_vinyl\":\"Surface\""},
        {"vinylizer:off", "\"sys_vinyl\":\"Off\""},
        {"vinylizer:mode=on", "\"sys_vinyl\":\"Surface\""},
        {"filter::master:set:vpt,mode=1", "\"sys_vpt\":\"Off\""},
        {"vpt:on", "\"sys_vpt\":\"Club\""},
        {"vpt:mode=2", "\"sys_vpt\":\"Concert Hall\""},
        {"vpt:off", "\"sys_vpt\":\"Off\""},
        {"vpt:on", "\"sys_vpt\":\"Concert Hall\""},
        {"disablesoundeffects", "\"sys_effects_disabled\":true"},
        {"reenablesoundeffects", "\"sys_effects_disabled\":false"},
        {"sourcedirect:on;clearaudioplus:on, dynamicnormalizer=1",
            "\"sys_direct_source\":true,\"sys_clearaudio\":true"},
        {"unrecognized\n\"\\\x7f", "\"sys_last_param\":\"unrecognized \\\"\\\\ \""},
    };
    dsp_chain_signal signal={0};
    char json[2048], command[128], *end;
    size_t i;
    dsp_sys_parse_param(&signal.sys,NULL);
    CHECK(dsp_format_chain_json(json,sizeof(json),NULL,&signal,0)>0);
    CHECK(strstr(json,"\"sys_seen\":true") && strstr(json,"\"sys_last_param\":\"\""));
    for (i=0;i<sizeof(cases)/sizeof(*cases);++i) {
        dsp_sys_parse_param(&signal.sys,cases[i].param);
        CHECK(dsp_format_chain_json(json,sizeof(json),NULL,&signal,0)>0);
        CHECK(strstr(json,cases[i].json));
        CHECK(dsp_sys_observed_json_tail(json)==strstr(json,",\"sys_seen\":true"));
    }
    memset(command,'x',sizeof(command));
    memcpy(command+100,";sourcedirect:off",sizeof(";sourcedirect:off"));
    dsp_sys_parse_param(&signal.sys,command);
    CHECK(strlen(signal.sys.last_param)==96 && !signal.sys.direct_source);
    CHECK(dsp_format_chain_json(json,sizeof(json),NULL,&signal,0)>0);
    end=strstr(json,"\"}\n");
    CHECK(end);
    end[1]=',';
    CHECK(!dsp_sys_observed_json_tail(json));
    /* Cold-boot DmpConfig::Get restoration: EQ_USE order independence + 1-based DC Phase. */
    memset(&signal, 0, sizeof(signal));
    CHECK(!dsp_sys_observe_dmpconfig(&signal.sys, 0x01, 1));
    CHECK(!dsp_sys_observe_dmpconfig(&signal.sys, 0x6f, 1)); /* _P1 preset key ignored */
    CHECK(!signal.sys.seen);
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0x25, 1)); /* SS_EQ10_ONOFF */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0x38, 2)); /* SS_EQ_USE = 10-Band */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0x11, 0)); /* SS_EQ6_ONOFF = 0 must not clear EQ10 */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0x39, 1)); /* SS_DCLINEAR_ONOFF */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0x3a, 1)); /* SS_DCLINEAR_FILTER = Type A Low */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0x10, 1)); /* SS_DN_ONOFF */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0xfb, 1)); /* DSEEAI_ONOFF */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0xfc, 1)); /* VINYL_ONOFF */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0xfd, 3)); /* VINYL_TYPE = Turntable (1-based) */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0x0e, 1)); /* SS_VPT_ONOFF */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0x0f, 1)); /* SS_VPT_MODE = Club */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0x3b, 1)); /* SS_CAPLUS_ONOFF */
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0x3c, 1)); /* SS_SRCDIRECT_ONOFF */
    CHECK(dsp_format_chain_json(json, sizeof(json), NULL, &signal, 0) > 0);
    CHECK(strstr(json, "\"sys_seen\":true") != NULL);
    CHECK(strstr(json, "\"sys_direct_source\":true") != NULL);
    CHECK(strstr(json, "\"sys_clearaudio\":true") != NULL);
    CHECK(strstr(json, "\"sys_eq_enabled\":true,\"sys_eq_type\":\"10-Band EQ\"") != NULL);
    CHECK(strstr(json, "\"sys_dsee\":\"DSEE AI\"") != NULL);
    CHECK(strstr(json, "\"sys_dc_phase\":\"Type A Low\"") != NULL);
    CHECK(strstr(json, "\"sys_dyn_norm\":true") != NULL);
    CHECK(strstr(json, "\"sys_vinyl\":\"Turntable\"") != NULL);
    CHECK(strstr(json, "\"sys_vpt\":\"Club\"") != NULL);
    CHECK(dsp_sys_observe_dmpconfig(&signal.sys, 0x3a, 9)); /* Type C High */
    CHECK(dsp_format_chain_json(json, sizeof(json), NULL, &signal, 0) > 0);
    CHECK(strstr(json, "\"sys_dc_phase\":\"Type C High\"") != NULL);
    return 0;
}

static int srconv_split_phase(void)
{
    /* ARM binary outputs for this fixture, for the scalar and NEON modes. */
    static const uint32_t expected[2][2][3] = {
        {{0xbd9a2a4f,0x3fbb9b03,0x3d6bc839}, {0x3ee22599,0xbed246e2,0x3eb8c585}},
        {{0xbf0531ba,0x3f0e4346,0xbe729562}, {0xbebcbd32,0x3f0b6dc8,0xbee469fa}}
    };
    float delay[2][40], output[2][3], table[3][9], pcm[6];
    const float *rows[3] = {table[0],table[1],table[2]};
    struct srconv_state s = {0};
    int32_t produced = -1;
    int ch, i, neon, input_rate, output_rate;
    long long previous_ms, last_ms;
    srconv_get_last_stats(NULL,NULL,&previous_ms);
    CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &s) == -110);
    s.has_handle = 1;
    CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &s) == -111);
    s.initialized = 1;
    s.max_frames = 2;
    CHECK(SRConv_RateConvert(NULL, pcm, 3, &produced, &s) == -113);
    CHECK(produced == -1);
    srconv_get_last_stats(NULL,NULL,&last_ms);
    CHECK(last_ms==previous_ms);
    s.input_rate = 32000; s.output_rate = 48000;
    s.up = 3; s.down = 2; s.channels = 2; s.mode = 2;
    s.taps = 8; s.half_length = 23; s.history = 32;
    s.load = srconv_loaded; s.store = srconv_store;
    s.forward = rows; s.reverse = rows;
    for (ch = 0; ch < 3; ++ch)
        for (i = 0; i < 9; ++i)
            table[ch][i] = (float)(((ch * 7 + i * 13) % 31 - 15) * 0.027);
    for (ch = 0; ch < 2; ++ch) {
        s.delay[ch] = delay[ch];
        s.output[ch] = output[ch];
    }
    for (neon = 0; neon <= 1; ++neon) {
        s.neon = neon;
        s.phase = 1;
        for (ch = 0; ch < 2; ++ch)
            for (i = 0; i < 40; ++i)
                delay[ch][i] = (float)(((i * 19 + ch * 17) % 47 - 23) * 0.041);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &s) == 0);
        srconv_get_last_stats(&input_rate,&output_rate,&last_ms);
        CHECK(input_rate==32000 && output_rate==48000 && last_ms>0 &&
              last_ms>=previous_ms && last_ms<=dsp_chain_now_ms());
        CHECK(produced == 3 && s.phase == 1 && s.input_units == 6);
        for (ch = 0; ch < 2; ++ch)
            for (i = 0; i < 3; ++i) {
                uint32_t bits;
                memcpy(&bits, pcm + 2 * i + ch, sizeof bits);
                CHECK(bits == expected[neon][ch][i]);
            }
    }
    /* Two-stage SingleTrackResampler telemetry: halved 8fs->4fs Pre-SRConv + 4fs->BT Main SRConv. */
    {
        struct srconv_state pre = s, main_stage = s;
        pre.mode = 1; main_stage.mode = 1;
        pre.up = 1; pre.down = 2; pre.phase = 0; pre.half_length = 4;
        main_stage.up = 1; main_stage.down = 2; main_stage.phase = 0; main_stage.half_length = 4;
        pre.input_rate = 192000; pre.output_rate = 96000;
        main_stage.input_rate = 192000; main_stage.output_rate = 96000;
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &pre) == 0);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &pre) == 0);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &main_stage) == 0);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &main_stage) == 0);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &main_stage) == 0);
        srconv_get_last_stats(&input_rate, &output_rate, &last_ms);
        CHECK(input_rate == 384000 && output_rate == 96000);
        main_stage.output_rate = 48000;
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &pre) == 0);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &pre) == 0);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &main_stage) == 0);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &main_stage) == 0);
        srconv_get_last_stats(&input_rate, &output_rate, &last_ms);
        CHECK(input_rate == 384000 && output_rate == 48000);
        /* Next block's Pre-SRConv chunks must not clobber 384000->48000 with 192000->96000. */
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &pre) == 0);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &pre) == 0);
        srconv_get_last_stats(&input_rate, &output_rate, &last_ms);
        CHECK(input_rate == 384000 && output_rate == 48000);
        pre.input_rate = 176400; pre.output_rate = 88200;
        main_stage.input_rate = 176400; main_stage.output_rate = 88200;
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &pre) == 0);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &pre) == 0);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &main_stage) == 0);
        CHECK(SRConv_RateConvert(NULL, pcm, 2, &produced, &main_stage) == 0);
        srconv_get_last_stats(&input_rate, &output_rate, &last_ms);
        CHECK(input_rate == 352800 && output_rate == 88200);
    }
    return 0;
}

/* Output must not depend on how the caller splits the stream. */
static int chunk_invariance(void) {
    enum { CHUNK_FRAMES=1500 };
    static const size_t chunks[]={1,63,64,65,7,128,129,2};
    static unsigned char in[CHUNK_FRAMES*8], whole[CHUNK_FRAMES*8], split[CHUNK_FRAMES*8];
    static const double sony[DSP_SONY_EQ10_BANDS]={3,-2,0,1,0,4,0,-5,2,1};
    dsp_config c;
    unsigned int seed=1;
    size_t i;
    int f, k;
    dsp_config_init(&c);
    c.eq.count=4; c.crossfeed.preset=DSP_CROSS_DEFAULT; c.balance=1.5; c.manual_preamp_db=6;
    for (k=0;k<c.eq.count;++k) {
        c.eq.filters[k].frequency=100.0*(k+1)*(k+1);
        c.eq.filters[k].gain_db=k%2 ? -4 : 5;
    }
    for (f=DSP_S16_LE;f<=DSP_S24_LE;++f) {
        size_t step=2*(size_t)(f==DSP_S16_LE ? 2 : (f==DSP_S24_3LE ? 3 : 4)), done=0;
        dsp_engine *a=dsp_create(RATE), *b=dsp_create(RATE);
        CHECK(a && b);
        CHECK(dsp_set_config(a,&c)==DSP_OK && dsp_set_config(b,&c)==DSP_OK);
        CHECK(dsp_set_sony_eq10(a,1,sony)==DSP_OK && dsp_set_sony_eq10(b,1,sony)==DSP_OK);
        for (i=0;i<sizeof(in);++i) { seed=seed*1103515245u+12345u; in[i]=(unsigned char)(seed>>16); }
        if (f==DSP_FLOAT_LE)
            for (i=0;i<sizeof(in)/4;++i) {
                float v=(float)in[4*i]/128.0f-1.0f;
                memcpy(in+4*i,&v,4);
            }
        /* The first pass includes the 50 ms fade; the second is entirely steady. */
        for (k=0;k<3;++k) {
            CHECK(dsp_process(a,(dsp_format)f,in,whole,CHUNK_FRAMES)==DSP_OK);
            for (done=0,i=0;done<CHUNK_FRAMES;++i) {
                size_t n=chunks[i%(sizeof(chunks)/sizeof(*chunks))];
                if (n>CHUNK_FRAMES-done) n=CHUNK_FRAMES-done;
                CHECK(dsp_process(b,(dsp_format)f,in+done*step,split+done*step,n)==DSP_OK);
                done+=n;
            }
            CHECK(memcmp(whole,split,CHUNK_FRAMES*step)==0);
        }
        dsp_destroy(a); dsp_destroy(b);
    }
    return 0;
}

static double bench_now_ms(void)
{
#ifdef CLOCK_MONOTONIC
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec * 1e-6;
#else
    return (double)clock() * 1000.0 / (double)CLOCKS_PER_SEC;
#endif
}

static void srconv_bench(void)
{
#if defined(HAVE_LIBSOXR) && defined(DSP_TEST_SRCONV)
    const int variants=4;
#else
    const int variants=2;
#endif
    enum {
        BENCH_PHASES = 320,
        BENCH_DOWN = 147,
        BENCH_TAPS = 32,
        BENCH_IN_FRAMES = 512,
        BENCH_OUT_CAP = 1200,
        BENCH_WARMUP = 10,
        BENCH_ITERS = 2000
    };
    float *forward = malloc((size_t)BENCH_PHASES * BENCH_TAPS * sizeof(float));
    float *reverse = malloc((size_t)BENCH_PHASES * BENCH_TAPS * sizeof(float));
    const float *fp[BENCH_PHASES];
    const float *rp[BENCH_PHASES];
    float *in_pcm = malloc((size_t)BENCH_IN_FRAMES * 2U * sizeof(float));
    float *out_pcm = malloc((size_t)BENCH_OUT_CAP * 2U * sizeof(float));
    float *delay0 = malloc((size_t)(BENCH_TAPS + BENCH_IN_FRAMES) * sizeof(float));
    float *delay1 = malloc((size_t)(BENCH_TAPS + BENCH_IN_FRAMES) * sizeof(float));
    float *filtered0 = malloc((size_t)BENCH_OUT_CAP * sizeof(float));
    float *filtered1 = malloc((size_t)BENCH_OUT_CAP * sizeof(float));
    double elapsed_ms[4] = {0.0, 0.0, 0.0, 0.0};
    volatile float sink = 0.0f;
    int p, k, i, neon;

    if (!forward || !reverse || !in_pcm || !out_pcm ||
        !delay0 || !delay1 || !filtered0 || !filtered1) {
        free(forward); free(reverse); free(in_pcm); free(out_pcm);
        free(delay0); free(delay1); free(filtered0); free(filtered1);
        fprintf(stderr, "SRConv bench: out of memory\n");
        return;
    }

    for (p = 0; p < BENCH_PHASES; ++p) {
        fp[p] = forward + (size_t)p * BENCH_TAPS;
        rp[p] = reverse + (size_t)p * BENCH_TAPS;
        for (k = 0; k < BENCH_TAPS; ++k) {
            float h = (float)(0.1 * cos(0.91 * k + 0.13 * p));
            forward[(size_t)p * BENCH_TAPS + k] = h;
            reverse[(size_t)(BENCH_PHASES - 1 - p) * BENCH_TAPS + (BENCH_TAPS - 1 - k)] = h;
        }
    }
    for (i = 0; i < BENCH_IN_FRAMES * 2; ++i)
        in_pcm[i] = (float)(0.5 * sin(0.11 * i));

    for (neon = 0; neon < variants; ++neon) {
        struct srconv_state s;
        double t0, t1;
        memset(&s, 0, sizeof s);
        memset(delay0, 0, (size_t)(BENCH_TAPS + BENCH_IN_FRAMES) * sizeof(float));
        memset(delay1, 0, (size_t)(BENCH_TAPS + BENCH_IN_FRAMES) * sizeof(float));
        s.has_handle = 1;
        s.initialized = 1;
        s.channels = 2;
        s.input_rate = 44100;
        s.output_rate = 96000;
        s.up = BENCH_PHASES;
        s.down = BENCH_DOWN;
        s.phase = BENCH_PHASES - 1;
        s.max_frames = BENCH_IN_FRAMES;
        s.half_length = BENCH_TAPS * BENCH_PHASES / 2;
        s.taps = BENCH_TAPS;
        s.history = BENCH_TAPS;
        s.load = srconv_load;
        s.store = srconv_store;
        s.forward = fp;
        s.reverse = rp;
        s.neon = neon != 0;
        s.delay[0] = delay0;
        s.delay[1] = delay1;
        s.input[0] = delay0 + BENCH_TAPS;
        s.input[1] = delay1 + BENCH_TAPS;
        s.output[0] = filtered0;
        s.output[1] = filtered1;
#if defined(HAVE_LIBSOXR) && defined(DSP_TEST_SRCONV)
        srconv_set_test_mode(neon<2 ? DSP_RESAMPLER_NEON : neon-1,DSP_RESAMPLER_LINEAR);
#endif

        for (i = 0; i < BENCH_WARMUP; ++i) {
            int32_t produced = 0;
            SRConv_RateConvert(in_pcm, out_pcm, BENCH_IN_FRAMES, &produced, &s);
            if (produced) sink += out_pcm[0];
        }
        t0 = bench_now_ms();
        for (i = 0; i < BENCH_ITERS; ++i) {
            int32_t produced = 0;
            SRConv_RateConvert(in_pcm, out_pcm, BENCH_IN_FRAMES, &produced, &s);
            if (produced) sink += out_pcm[0];
        }
        t1 = bench_now_ms();
        elapsed_ms[neon] = t1 - t0;
    }
    (void)sink;
    printf("SRConv bench: scalar=%.2fms neon=%.2fms speedup=%.2fx\n",
           elapsed_ms[0], elapsed_ms[1],
           elapsed_ms[1] > 0.0 ? (elapsed_ms[0] / elapsed_ms[1]) : 0.0);
#if defined(HAVE_LIBSOXR) && defined(DSP_TEST_SRCONV)
    printf("SRConv bench: soxr_hq=%.2fms soxr_vhq=%.2fms\n",elapsed_ms[2],elapsed_ms[3]);
    srconv_set_test_mode(-1,DSP_RESAMPLER_LINEAR);
#endif

    free(forward); free(reverse); free(in_pcm); free(out_pcm);
    free(delay0); free(delay1); free(filtered0); free(filtered1);
}

#ifdef DSP_TEST_BT_HOOK
extern int dc_phase_linearizer_reset(void *state);
extern int dc_phase_linearizer_proc_CortexA7_ASM(void *state, const int32_t *in, int32_t *out, int frames);

static int dc_phase_linearizer_stereo(void) {
    /* 1st-order 4 Hz HPF at 48 kHz on stage 0, identity pass-through on stages 1 & 2. */
    float state[16];
    int32_t buf[128 * 2] = {0};
    int iter, f;
    memset(state, 0, sizeof(state));
    state[0] = -0.9994765f; state[1] = 0.9997383f; state[2] = -0.9997383f;
    state[3] = 0.0f;        state[4] = 1.0f;       state[5] = 0.0f;
    state[6] = 0.0f;        state[7] = 1.0f;       state[8] = 0.0f;

    CHECK(dc_phase_linearizer_proc_CortexA7_ASM(state, buf, buf, 0) == 1);
    CHECK(dc_phase_linearizer_proc_CortexA7_ASM(state, buf, buf, -4) == 1);
    CHECK(dc_phase_linearizer_reset(state) == 0);

    /* One-sided DC (L = +0.25 FS, R = 0): R must remain exact 0, L must decay toward 0. */
    for (iter = 0; iter < 150; ++iter) {
        for (f = 0; f < 128; ++f) {
            buf[f * 2 + 0] = 536870912;
            buf[f * 2 + 1] = 0;
        }
        CHECK(dc_phase_linearizer_proc_CortexA7_ASM(state, buf, buf, 128) == 0);
        for (f = 0; f < 128; ++f) {
            CHECK(buf[f * 2 + 1] == 0);
        }
    }
    CHECK(abs(buf[127 * 2 + 0]) < 100000);

    /* Anti-phase stereo must produce exact opposite outputs with zero crosstalk. */
    CHECK(dc_phase_linearizer_reset(state) == 0);
    for (f = 0; f < 128; ++f) {
        int32_t s = (int32_t)(100000000.0 * sin(2.0 * 3.14159265358979323846 * 20.0 * f / 48000.0));
        buf[f * 2 + 0] = s;
        buf[f * 2 + 1] = -s;
    }
    CHECK(dc_phase_linearizer_proc_CortexA7_ASM(state, buf, buf, 128) == 0);
    for (f = 0; f < 128; ++f) {
        CHECK(buf[f * 2 + 0] == -buf[f * 2 + 1]);
    }

    /* Clamping must bound output to Sony's [-2147483648, 2147483392] range. */
    state[0] = 0.0f; state[1] = 4.0f; state[2] = 0.0f;
    CHECK(dc_phase_linearizer_reset(state) == 0);
    buf[0] = 1000000000; buf[1] = -1000000000;
    CHECK(dc_phase_linearizer_proc_CortexA7_ASM(state, buf, buf, 1) == 0);
    CHECK(buf[0] == 2147483392 && buf[1] == (-2147483647 - 1));
    return 0;
}
#endif

int main(void) {
    int result=peq(); if (!result) result=band_balance(); if (!result) result=autoeq(); if (!result) result=crossfeed(); if (!result) result=tags(); if (!result) result=fade(); if (!result) result=rapid_fade(); if (!result) result=watcher(); if (!result) result=formats();
    if (!result) result=usb_to_bt_ini();
    if (!result) result=ldac_24bit_ini();
    if (!result) result=presets();
    if (!result) result=tuning();
    if (!result) result=sony_eq10();
    if (!result) result=hold_hotkey();
    if (!result) result=unity_passthrough();
    if (!result) result=s24_in_s32();
    if (!result) result=limiter_transparency_and_clamp();
    if (!result) result=shelf_high_q();
    if (!result) result=peq16_bs2b_limiter_stress();
    if (!result) result=chunk_invariance();
    if (!result) result=srconv_equivalence();
    if (!result) result=srconv_split_phase();
    if (!result) result=chain_json();
    if (!result) result=sony_system_dsp();
#ifdef DSP_TEST_BT_HOOK
    if (!result) result=dc_phase_linearizer_stereo();
#endif
#if defined(HAVE_LIBSOXR) && defined(DSP_TEST_SRCONV)
    if (!result) {
        result=srconv_soxr();
        if (!result) puts("custom DSP libsoxr HQ/VHQ: PASS");
    }
#endif
#ifdef DSP_TEST_ALSA_HOOK
    if (!result) result=wired_alsa();
#endif
#ifdef DSP_TEST_BT_HOOK
    if (!result) result=a2dp_bt();
    if (!result) result=a2dp_bt_repeated_status_no_glitch();
#endif
    if (!result) {
        const char *bench = getenv("CUSTOM_DSP_BENCH");
        puts("custom DSP tests: PASS");
        if (bench && strcmp(bench, "1") == 0)
            srconv_bench();
    }
    return result;
}
