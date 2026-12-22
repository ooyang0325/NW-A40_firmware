#ifndef MOCK_BT_H
#define MOCK_BT_H

#include <stdint.h>
#include <stddef.h>

struct mock_bt_state {
    uint32_t rate, channels;
    uint8_t codec;
    uint16_t length;
    const uint8_t *input;
    uint8_t written[UINT16_MAX];
    size_t written_length;
    unsigned int sends;
    int result, append;
};

int BtMwAvSrcRequestSetSoundStatus(uint32_t rate, uint32_t channels, uint8_t codec);
int BtMwAvSrcRequestSendData(uint16_t length, uint8_t *data);
void mock_bt_bind(struct mock_bt_state *state);

#ifndef __linux__
int mock_bt_loaded(void);
int mock_bt_status(uint32_t rate, uint32_t channels, uint8_t codec);
int mock_bt_send(uint16_t length, uint8_t *data);
#endif

#endif
