#include "mock_service_abi.h"
#include "mock_alsa.h"
#include "mock_bt.h"

#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        return 1; \
    } \
} while (0)

static void *load_local(const char *name)
{
    void *lib = dlopen(name, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        fprintf(stderr, "%s\n", dlerror());
        exit(1);
    }
    return lib;
}

static void load_symbol(void *handle, const char *name, void *target)
{
    void *symbol = dlsym(handle, name);
    if (!symbol) {
        fprintf(stderr, "%s\n", dlerror());
        exit(1);
    }
    memcpy(target, &symbol, sizeof(symbol));
}

static int active_report(const char *file)
{
    char start[64];
    int active;
    FILE *stream = fopen(file, "r");
    if (!stream)
        return 0;
    active = fgets(start, sizeof(start), stream) && strstr(start, "\"active\":true");
    fclose(stream);
    return active;
}

static int test_ldac(const char *config_path, struct mock_bt_state *bt, int (*send)(uint16_t, uint8_t *))
{
    uint32_t param[5] = {0, 0, 0, 0, 4};
    int32_t pcm[] = {INT32_MIN, INT32_MAX, -32769, 32768};
    int16_t expected[] = {INT16_MIN, INT16_MAX, -1, 1};
    int cap = 0, i;
    int (*collect)(void *);
    int (*add)(void *, int);
    int (*set_param)(void *, const void *);
    int (*encoder_init)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    void (*set_wlength)(uint8_t);
    void (*notify)(void *, uint32_t, uint32_t, uint32_t, uint8_t);
    const uint8_t *wlength;
    void *blueangel;
    FILE *config;

    load_local("libaudiohal-a2dpsnksingletrack.so");
    blueangel = load_local("libbluetooth.blueangel.so");
    load_symbol(blueangel, "mock_wlength", &wlength);
    load_symbol(RTLD_DEFAULT, COLLECT_A2DP_CAP, &collect);
    load_symbol(RTLD_DEFAULT, ADD_INT_BUFFER_CAP, &add);
    load_symbol(RTLD_DEFAULT, SET_A2DP_PARAM, &set_param);
    load_symbol(RTLD_DEFAULT, "btmtk_a2dp_stream_data_ldac_encoder_init", &encoder_init);
    load_symbol(RTLD_DEFAULT, "btmtk_a2dp_ldac_set_ldac_wlength", &set_wlength);
    load_symbol(RTLD_DEFAULT, NOTIFY_BT_STATUS, &notify);

    errno = EAGAIN;
    CHECK(collect(&cap) == 0 && cap == 4 && errno == EAGAIN);
    CHECK(add(&cap, 2) == 0 && cap == 2 && errno == EAGAIN);
    CHECK(encoder_init(1, 2, 3, 4, 5, 2, 679, 8) == 4);
    set_wlength(2);
    CHECK(*wlength == 4);
    CHECK(set_param(&cap, param) == 0 && errno == EBUSY);
    notify(NULL, 1, 48000, 2, 0);
    for (i = 0; i < 80; ++i) {
        CHECK(send(sizeof(pcm), (uint8_t *)pcm) == 0);
        if (bt->written_length == sizeof(expected))
            break;
        usleep(50000);
    }
    CHECK(i < 80 && !memcmp(bt->written, expected, sizeof(expected)));

    notify(NULL, 5, 48000, 2, 0);
    CHECK(send(sizeof(pcm), (uint8_t *)pcm) == 0);
    CHECK(bt->written_length == sizeof(pcm) && !memcmp(bt->written, pcm, sizeof(pcm)));
    param[4] = 2;
    CHECK(set_param(NULL, param) < 0);
    CHECK(encoder_init(1, 2, 3, 4, 5, 2, 679, 8) == 4);
    config = fopen(config_path, "w");
    CHECK(config && fputs("[DSP]\nbypass=on\nldac_24bit=0\n", config) >= 0);
    CHECK(fclose(config) == 0);
    /* Mid-stream config toggle must NOT downconvert while encoder is still at wlength=4. */
    CHECK(send(sizeof(pcm), (uint8_t *)pcm) == 0);
    CHECK(bt->written_length == sizeof(pcm) && !memcmp(bt->written, pcm, sizeof(pcm)));
    errno = EAGAIN;
    CHECK(collect(&cap) == 0 && cap == 2);
    /* Even if global_ldac_wlength was retained as 4 from a prior 24-bit session,
       re-initializing with ldac_24bit=0 must drop wlength back to 2 (S16_LE). */
    CHECK(encoder_init(1, 2, 3, 4, 5, 4, 679, 8) == 2);
    /* Once encoder re-initializes at wlength=2 while input is S32, downconvert to S16. */
    CHECK(send(sizeof(pcm), (uint8_t *)pcm) == 0);
    CHECK(bt->written_length == sizeof(expected) && !memcmp(bt->written, expected, sizeof(expected)));
    config = fopen(config_path, "w");
    CHECK(config && fputs("[DSP]\nbypass=on\nldac_24bit=1\n", config) >= 0);
    CHECK(fclose(config) == 0);
    CHECK(set_param(&cap, param) == 0);
    CHECK(encoder_init(1, 2, 3, 4, 5, 2, 679, 8) == 2);
    set_wlength(2);
    CHECK(*wlength == 2);
    return 0;
}

int main(void)
{
    const void *forwarded = NULL;
    static const char param[] = "DseeAi=on";
    unsigned char sso[12] = {(sizeof(param) - 1) * 2};
    unsigned char eq10[EQ10_GAIN_OFFSET + EQ10_BANDS * sizeof(int)] = {0};
    uint32_t rules[RULE_COUNT] = {0}, received[RULE_COUNT] = {0};
    uint32_t hq_cfg[0x6c / sizeof(uint32_t)] = {123};
    struct mock_pcm wired = {.params = {44100, 2, 2}, .write_result = 1};
    static struct mock_bt_state bt;
    int16_t pcm[] = {1000, -1000};
    const char *config_path = getenv("CUSTOM_DSP_CONFIG");
    FILE *config;
    void *bt_lib;
    int i;
    void (*set_rules)(void *, uint32_t *);
    int (*set_params)(void *, const void *);
    int (*update_eq10)(void *, int, int);
    short (*hq_eq)(int, uint32_t *, uint32_t, uint32_t);
    long (*write_pcm)(void *, const void *, unsigned long);
    void (*bind_bt)(struct mock_bt_state *);
    int (*bt_status)(uint32_t, uint32_t, uint8_t);
    int (*bt_send)(uint16_t, uint8_t *);

    /* No DT_NEEDED links to these DSOs: the hook must find RTLD_LOCAL originals. */
    load_local("libConnMgrService.so");
    load_local("libSoundServiceFw.so");
    load_local("libasound.so");
    bt_lib = load_local("libBtMw.so");
    load_symbol(RTLD_DEFAULT, SET_RULES, &set_rules);
    load_symbol(RTLD_DEFAULT, SET_PARAMS, &set_params);
    load_symbol(RTLD_DEFAULT, UPDATE_EQ10, &update_eq10);
    load_symbol(RTLD_DEFAULT, "EffectSetParamHQEQ_10bandEQ", &hq_eq);
    load_symbol(RTLD_DEFAULT, "snd_pcm_writei", &write_pcm);
    load_symbol(RTLD_DEFAULT, "BtMwAvSrcRequestSetSoundStatus", &bt_status);
    load_symbol(RTLD_DEFAULT, "BtMwAvSrcRequestSendData", &bt_send);
    load_symbol(bt_lib, "mock_bt_bind", &bind_bt);

    rules[UAC_HOST] = 1;
    rules[3] = 42;
    set_rules(received, rules);
    CHECK(received[A2DP_SINK] == 1 && rules[A2DP_SINK] == 0);
    received[A2DP_SINK] = 0;
    CHECK(memcmp(received, rules, sizeof(rules)) == 0);
    rules[UAC_HOST] = 0;
    set_rules(received, rules);
    CHECK(memcmp(received, rules, sizeof(rules)) == 0);
    CHECK(config_path && (config = fopen(config_path, "w")));
    CHECK(fputs("[DSP]\nusb_to_bt=0\n", config) >= 0);
    CHECK(fclose(config) == 0);
    rules[UAC_HOST] = 1;
    set_rules(received, rules);
    CHECK(memcmp(received, rules, sizeof(rules)) == 0);

    memcpy(sso + 1, param, sizeof(param));
    CHECK(set_params(&forwarded, sso) == 17 && forwarded == sso);
    CHECK(update_eq10(eq10, 1, 4) == 23 && errno == EAGAIN);
    CHECK(write_pcm(&wired, pcm, 1) == 1 && wired.written_ptr);
    for (i = 0; i < EQ10_BANDS; ++i)
        hq_cfg[0xd + i] = 10;
    CHECK(hq_eq(41, hq_cfg, sizeof(hq_cfg), 19) == 29);
    CHECK(hq_cfg[0xd] == 10);

    CHECK((config = fopen(config_path, "w")));
    CHECK(fputs("[DSP]\nusb_to_bt=0\nbypass=on\nldac_24bit=1\n", config) >= 0);
    CHECK(fclose(config) == 0);

    bind_bt(&bt);
    CHECK(bt_status(48000, 2, 7) == 0);
    CHECK(bt.rate == 48000 && bt.channels == 2 && bt.codec == 7);
    for (i = 0; i < 80; ++i) {
        CHECK(bt_send(sizeof(pcm), (uint8_t *)pcm) == 0);
        if (active_report("/tmp/custom_dsp_chain.json") &&
            active_report("/tmp/custom_dsp_chain_bt.json"))
            break;
        usleep(50000);
    }
    CHECK(bt.sends && bt.written_length == sizeof(pcm));
    CHECK(i < 80);
    CHECK(test_ldac(config_path, &bt, bt_send) == 0);
    puts("ARMv7 preload service integration: PASS");
    return 0;
}
