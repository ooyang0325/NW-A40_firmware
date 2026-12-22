#include "mock_bt.h"
#include <string.h>

#ifdef __linux__
#define mock_bt_status BtMwAvSrcRequestSetSoundStatus
#define mock_bt_send BtMwAvSrcRequestSendData
#endif

static struct mock_bt_state *sink;

void mock_bt_bind(struct mock_bt_state *state) { sink=state; }

#ifndef __linux__
int mock_bt_loaded(void) { return sink!=NULL; }
#endif

int mock_bt_status(uint32_t rate, uint32_t channels, uint8_t codec) {
    sink->rate=rate;
    sink->channels=channels;
    sink->codec=codec;
    return sink->result;
}

int mock_bt_send(uint16_t length, uint8_t *data) {
    sink->length=length;
    sink->input=data;
    ++sink->sends;
    if (data) memcpy(sink->written,data,length);
    return sink->result;
}
