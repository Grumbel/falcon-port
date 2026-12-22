/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#ifndef FALCON_SOUND_H
#define FALCON_SOUND_H

#include <SDL3/SDL.h>
#include <opl3.h>
#include <unicorn/unicorn.h>

enum { FM_RATE = 49716, FM_WRITES = 4096 };

typedef struct {
    uint64_t time;
    uint8_t reg, data;
} FmWrite;

typedef struct {
    SDL_AudioStream *fm;
    opl3_chip chip;
    bool fm_attempted;
    // Shared with the audio thread under the lock of the stream
    FmWrite writes[FM_WRITES]; // Not yet heard, by wall clock
    unsigned write_read, write_end;
    uint64_t fm_time; // Of the next sample
    uint8_t reg, timer;
    uint64_t overflow;    // When the timer runs out, or zero
    unsigned timer_reads; // Of the status since the timer started
    SDL_AudioStream *stream;
    unsigned pit_rate, direct_rate; // Now, and at the last direct sample
    uint8_t direct[128];
    unsigned pending;
    uint64_t last_sample;
    /* Guest times at which the DSP interrupt is due and the queued audio
       ends; lead is the silence that starts each sound, in nanoseconds. */
    uint64_t deadline, end, lead;
    unsigned rate, command, arguments, length, block_samples;
    uint16_t dma_address, dma_count;
    uint8_t dma_page, response[2];
    unsigned responses;
    bool dma_high, audio_attempted, reset, repeat, paused;
} Sound;

unsigned sound_in(Sound *sound, unsigned port);
void sound_out(Sound *sound, uc_engine *cpu, unsigned port, uint8_t value, uint64_t now);
void sound_repeat(Sound *sound, uc_engine *cpu, uint64_t now);
void sound_flush(Sound *sound, uint64_t now);
/* The synthesizer without a device, by wall clock */
void sound_write_fm(Sound *sound, uint8_t reg, uint8_t data, uint64_t now);
void sound_mix_fm(Sound *sound, int16_t *samples, unsigned frames, uint64_t now);
void sound_destroy(Sound *sound);

#endif
