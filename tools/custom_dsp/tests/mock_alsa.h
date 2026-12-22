#ifndef MOCK_ALSA_H
#define MOCK_ALSA_H

struct mock_params {
    unsigned int rate, channels;
    int format;
};

struct mock_pcm {
    struct mock_params params;
    const void *written_ptr;
    unsigned char written[8];
    long write_result;
    int current_error;
};

#endif
