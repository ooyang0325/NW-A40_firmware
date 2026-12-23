#include "mock_service_abi.h"

#include <errno.h>
#include <string.h>

#ifdef MOCK_CONNMGR
void set_rules(void *, uint32_t *) __asm__(SET_RULES);
void set_rules(void *self, uint32_t *rules)
{
    memcpy(self, rules, RULE_COUNT * sizeof(*rules));
}
#elif defined(MOCK_A2DP_HAL)
int add_int_buffer_cap(void *, int) __asm__(ADD_INT_BUFFER_CAP);
int add_int_buffer_cap(void *cap, int bytes)
{
    *(int *)cap = bytes;
    return errno == EAGAIN ? 0 : -EINVAL;
}

int collect_a2dp_cap(void *) __asm__(COLLECT_A2DP_CAP);
int collect_a2dp_cap(void *self)
{
    return add_int_buffer_cap(self, 2);
}

int set_a2dp_param(void *, const void *) __asm__(SET_A2DP_PARAM);
int set_a2dp_param(void *self, const void *value)
{
    errno = EBUSY;
    return self && value ? 0 : -EINVAL;
}
#elif defined(MOCK_BLUEANGEL)
uint8_t mock_wlength;

int btmtk_a2dp_stream_data_ldac_encoder_init(uint32_t a1, uint32_t a2, uint32_t a3,
                                            uint32_t a4, uint32_t a5, uint32_t wlength,
                                            uint32_t mtu, uint32_t a8)
{
    if (a1 != 1 || a2 != 2 || a3 != 3 || a4 != 4 || a5 != 5 || mtu != 679 || a8 != 8)
        return -EINVAL;
    return (int)wlength;
}

void btmtk_a2dp_ldac_set_ldac_wlength(uint8_t wlength)
{
    mock_wlength = wlength;
}
#else
int set_params(void *, const void *) __asm__(SET_PARAMS);
int set_params(void *self, const void *value)
{
    *(const void **)self = value;
    return 17;
}

int update_eq10(void *, int, int) __asm__(UPDATE_EQ10);
int update_eq10(void *self, int enable, int gain)
{
    unsigned char *object = self;
    int gains[EQ10_BANDS] = {0};
    gains[0] = gain;
    object[EQ10_ENABLE_OFFSET] = (unsigned char)enable;
    memcpy(object + EQ10_GAIN_OFFSET, gains, sizeof(gains));
    errno = EAGAIN;
    return 23;
}

short EffectSetParamHQEQ_10bandEQ(int handle, uint32_t *cfg, uint32_t size, uint32_t mode)
{
    unsigned int band;
    if (handle != 41 || !cfg || size != 0x6c || mode != 19 || cfg[0] != 123)
        return -EINVAL;
    for (band = 0; band < EQ10_BANDS; ++band)
        if (cfg[0xd + band] != 0)
            return -EINVAL;
    return 29;
}
#endif
