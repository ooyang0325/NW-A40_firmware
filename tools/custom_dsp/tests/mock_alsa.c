#include "mock_alsa.h"
#include <stdlib.h>
#include <string.h>

int snd_pcm_hw_params(void *pcm, void *params) {
    ((struct mock_pcm *)pcm)->params=*(struct mock_params *)params;
    return 0;
}

int snd_pcm_close(void *pcm) { (void)pcm; return 0; }

long snd_pcm_writei(void *pcm, const void *buffer, unsigned long frames) {
    struct mock_pcm *p=pcm;
    size_t size=p->params.format==2 ? 2 : 4;
    p->written_ptr=buffer;
    if (frames && buffer) memcpy(p->written,buffer,size*p->params.channels);
    return p->write_result;
}

int snd_pcm_hw_params_malloc(void **params) {
    *params=malloc(sizeof(struct mock_params));
    return *params ? 0 : -1;
}

void snd_pcm_hw_params_free(void *params) { free(params); }

int snd_pcm_hw_params_current(void *pcm, void *params) {
    struct mock_pcm *p=pcm;
    if (p->current_error) return p->current_error;
    *(struct mock_params *)params=p->params;
    return 0;
}

int snd_pcm_stream(void *pcm) { return ((struct mock_pcm *)pcm)->stream; }

const char *snd_pcm_name(void *pcm) {
    const char *name=((struct mock_pcm *)pcm)->name;
    return name ? name : "hw:0,0";
}

int snd_pcm_sw_params_set_start_threshold(void *pcm, void *swparams, unsigned long val) {
    (void)swparams;
    ((struct mock_pcm *)pcm)->start_threshold=val;
    return 0;
}

int rate_legacy(const struct mock_params *p) { return (int)p->rate; }
int channels_legacy(const struct mock_params *p) { return (int)p->channels; }
int format_legacy(const struct mock_params *p) { return p->format; }

int rate_modern(const struct mock_params *p, unsigned int *rate, int *dir) {
    *rate=p->rate;
    if (dir) *dir=0;
    return 0;
}
int channels_modern(const struct mock_params *p, unsigned int *channels) { *channels=p->channels; return 0; }
int format_modern(const struct mock_params *p, int *format) { *format=p->format; return 0; }
int set_buf_time_modern(void *pcm, struct mock_params *p, unsigned int *val, int *dir) {
    (void)pcm; (void)dir;
    p->buffer_time=*val;
    return 0;
}
int set_per_time_modern(void *pcm, struct mock_params *p, unsigned int *val, int *dir) {
    (void)pcm; (void)dir;
    p->period_time=*val;
    return 0;
}
int get_per_size_modern(const struct mock_params *p, unsigned long *val, int *dir) {
    *val=p->period_size;
    if (dir) *dir=0;
    return 0;
}
int get_buf_size_modern(const struct mock_params *p, unsigned long *val) {
    *val=p->buffer_size;
    return 0;
}

__asm__(".symver rate_legacy,snd_pcm_hw_params_get_rate@ALSA_0.9\n"
        ".symver channels_legacy,snd_pcm_hw_params_get_channels@ALSA_0.9\n"
        ".symver format_legacy,snd_pcm_hw_params_get_format@ALSA_0.9\n"
        ".symver rate_modern,snd_pcm_hw_params_get_rate@@ALSA_0.9.0rc4\n"
        ".symver channels_modern,snd_pcm_hw_params_get_channels@@ALSA_0.9.0rc4\n"
        ".symver format_modern,snd_pcm_hw_params_get_format@@ALSA_0.9.0rc4\n"
        ".symver set_buf_time_modern,snd_pcm_hw_params_set_buffer_time_near@@ALSA_0.9.0rc4\n"
        ".symver set_per_time_modern,snd_pcm_hw_params_set_period_time_near@@ALSA_0.9.0rc4\n"
        ".symver get_per_size_modern,snd_pcm_hw_params_get_period_size@@ALSA_0.9.0rc4\n"
        ".symver get_buf_size_modern,snd_pcm_hw_params_get_buffer_size@@ALSA_0.9.0rc4");
