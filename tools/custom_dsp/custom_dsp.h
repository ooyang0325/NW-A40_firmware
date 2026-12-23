#ifndef CUSTOM_DSP_H
#define CUSTOM_DSP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DSP_MAX_BANDS 16
#define DSP_SONY_EQ10_BANDS 10
#define DSP_MAX_FILTERS 64
#define DSP_FADE_MS 50

typedef enum { DSP_S16_LE, DSP_S24_3LE, DSP_S32_LE, DSP_FLOAT_LE, DSP_S24_LE } dsp_format;
typedef enum { DSP_PEAK, DSP_LOW_SHELF, DSP_HIGH_SHELF, DSP_LOW_PASS, DSP_HIGH_PASS } dsp_filter_type;
typedef enum { DSP_CROSS_OFF, DSP_CROSS_DEFAULT, DSP_CROSS_CHU_MOY, DSP_CROSS_JAN_MEIER, DSP_CROSS_CUSTOM } dsp_cross_preset;
typedef enum { DSP_RG_OFF, DSP_RG_TRACK, DSP_RG_ALBUM } dsp_rg_mode;
typedef enum { DSP_TUNING_OFF = 0, DSP_TUNING_WM1A = 1, DSP_TUNING_WM1Z = 2, DSP_TUNING_DMPZ1 = 3 } dsp_tuning_mode;
typedef enum { DSP_RESAMPLER_NEON = 0, DSP_RESAMPLER_SOXR_HQ = 1, DSP_RESAMPLER_SOXR_VHQ = 2 } dsp_resampler_mode;
typedef enum { DSP_RESAMPLER_LINEAR = 0, DSP_RESAMPLER_MIN_PHASE = 1 } dsp_resampler_phase;
typedef enum { DSP_OK = 0, DSP_ERROR = -1, DSP_NO_CHANGE = 1 } dsp_status;

typedef struct {
    int enabled;
    dsp_filter_type type;
    double frequency, gain_db, q;
} dsp_filter;

typedef struct {
    int enabled;
    double preamp_db;
    int auto_preamp;
    int count;
    dsp_filter filters[DSP_MAX_BANDS];
} dsp_eq;

typedef struct {
    dsp_cross_preset preset;
    double cutoff_hz, feed_db;
} dsp_crossfeed;

typedef struct {
    dsp_rg_mode mode;
    int prevent_clipping;
    double fallback_db;
} dsp_replaygain_config;

typedef struct {
    double track_gain, track_peak, album_gain, album_peak;
    unsigned int present;
} dsp_replaygain_tags;

#define DSP_TAG_TRACK_GAIN 1u
#define DSP_TAG_TRACK_PEAK 2u
#define DSP_TAG_ALBUM_GAIN 4u
#define DSP_TAG_ALBUM_PEAK 8u

typedef struct {
    dsp_eq eq;
    dsp_crossfeed crossfeed;
    dsp_replaygain_config replaygain;
    double manual_preamp_db;
    double balance;
    int limiter;
    int bypass;
    dsp_tuning_mode tuning;
    dsp_resampler_mode resampler;
    dsp_resampler_phase resampler_phase;
    int usb_to_bt;
    int ldac_24bit;
} dsp_config;

typedef struct dsp_engine dsp_engine;

void dsp_config_init(dsp_config *config);
void dsp_eq_init(dsp_eq *eq);
void dsp_filter_init(dsp_filter *filter);
int dsp_config_validate(const dsp_config *config);
dsp_engine *dsp_create(unsigned int sample_rate);
void dsp_destroy(dsp_engine *engine);
int dsp_set_sample_rate(dsp_engine *engine, unsigned int sample_rate);
int dsp_set_config(dsp_engine *engine, const dsp_config *config);
int dsp_set_sony_eq10(dsp_engine *engine, int enabled, const double gains_db[DSP_SONY_EQ10_BANDS]);
int dsp_get_config(const dsp_engine *engine, dsp_config *config);
int dsp_set_bypass(dsp_engine *engine, int bypass);
int dsp_set_direct_source(dsp_engine *engine, int direct);
int dsp_set_native_dsd(dsp_engine *engine, int native_dsd);
int dsp_set_replaygain_tags(dsp_engine *engine, const dsp_replaygain_tags *tags);
int dsp_process(dsp_engine *engine, dsp_format format, const void *input, void *output, size_t frames);
void dsp_reset(dsp_engine *engine);
int dsp_alsa_configure(void *pcm, dsp_format format, unsigned int sample_rate, unsigned int channels);
int dsp_alsa_set_direct_source(int direct);
int dsp_alsa_set_native_dsd(int native);
int dsp_alsa_toggle_bypass(void);
int dsp_a2dp_write(dsp_format format, unsigned int sample_rate, const void *input, void *output, size_t frames);

double dsp_db_to_linear(double db);
double dsp_linear_to_db(double linear);
double dsp_eq_peak_db(const dsp_eq *eq, unsigned int sample_rate);
double dsp_eq_auto_preamp(const dsp_eq *eq, unsigned int sample_rate);
double dsp_replaygain_gain(const dsp_replaygain_config *config, const dsp_replaygain_tags *tags);
int dsp_parse_autoeq(const char *text, dsp_config *config);
int dsp_parse_autoeq_file(const char *path, dsp_config *config);
int dsp_parse_ini(const char *text, dsp_config *config);
int dsp_parse_ini_file(const char *path, dsp_config *config);
int dsp_parse_config_file(const char *path, dsp_config *config);
int dsp_parse_tags(dsp_replaygain_tags *tags, const unsigned char *data, size_t length, const char *format);
int dsp_parse_tags_file(dsp_replaygain_tags *tags, const char *path);

typedef struct dsp_config_watcher dsp_config_watcher;
dsp_config_watcher *dsp_config_watch(const char *path, dsp_engine *engine);
dsp_config_watcher *dsp_config_watch_presets(const char *path, dsp_engine *engine);
int dsp_config_poll(dsp_config_watcher *watcher);
void dsp_config_watch_destroy(dsp_config_watcher *watcher);

typedef void (*dsp_hotkey_callback)(void *context);
typedef struct dsp_hotkey_monitor dsp_hotkey_monitor;
dsp_hotkey_monitor *dsp_hotkey_start(dsp_hotkey_callback callback, void *context);
void dsp_hotkey_stop(dsp_hotkey_monitor *monitor);

#ifdef __cplusplus
}
#endif
#endif
