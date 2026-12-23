#include "mock_service_abi.h"

#include <errno.h>
#include <string.h>

#ifdef MOCK_CONNMGR
void set_rules(void *, uint32_t *) __asm__(SET_RULES);
void set_rules(void *self, uint32_t *rules)
{
    memcpy(self, rules, RULE_COUNT * sizeof(*rules));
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
