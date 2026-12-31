#ifndef MOCK_ALSA_H
#define MOCK_ALSA_H

struct mock_params {
    unsigned int rate, channels;
    int format;
    unsigned int buffer_time, period_time;
    unsigned long buffer_size, period_size;
};

struct mock_pcm {
    struct mock_params params;
    const void *written_ptr;
    unsigned char written[8];
    long write_result;
    int current_error;
    int stream;
    unsigned long start_threshold;
    const char *name;
};

#endif
