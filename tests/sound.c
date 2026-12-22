/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "sound.h"

#include <assert.h>
#include <stdlib.h>

enum { PERIOD = 2048 };

/* Notes keep their distance although the device takes long periods. */
static void timing(void)
{
    static Sound s;
    static int16_t samples[2 * PERIOD];
    const uint64_t start = SDL_NS_PER_SECOND, period = PERIOD * SDL_NS_PER_SECOND / FM_RATE;
    // A sine with an instant attack and release on the first channel
    static const uint8_t voice[][2] = {{0x20, 0x21}, {0x40, 0x3f}, {0x60, 0xff}, {0x80, 0x0f},
                                       {0x23, 0x21}, {0x43, 0x00}, {0x63, 0xff}, {0x83, 0x0f},
                                       {0xc0, 0x31}, {0xa0, 0x98}};
    OPL3_Reset(&s.chip, FM_RATE);
    for (size_t i = 0; i < SDL_arraysize(voice); ++i)
        sound_write_fm(&s, voice[i][0], voice[i][1], start);
    // Eight notes, 25 ms apart and 10 ms long
    unsigned next = 0, notes = 0, quiet = PERIOD, first = 0, position = 0;
    for (unsigned i = 1; i < 12; ++i) {
        uint64_t now = start + i * period;
        for (; next < 16; ++next) {
            uint64_t at = start + (next / 2 * 25 + next % 2 * 10 + 5) * SDL_NS_PER_MS;
            if (at > now)
                break;
            sound_write_fm(&s, 0xb0, next % 2 ? 0x11 : 0x31, at);
        }
        sound_mix_fm(&s, samples, PERIOD, now);
        for (unsigned j = 0; j < PERIOD; ++j, ++position) {
            if (abs(samples[2 * j]) < 200) {
                ++quiet;
                continue;
            }
            if (quiet > FM_RATE / 200) {
                if (!notes)
                    first = position;
                int late = (int)(position - first) - (int)(notes * FM_RATE / 40);
                assert(abs(late) < FM_RATE / 500);
                ++notes;
            }
            quiet = 0;
        }
    }
    assert(notes == 8);
}

/* The timer runs out within the 200 reads that the game allows. */
static void detection(void)
{
    static Sound s = {.fm_attempted = true};
    const uint8_t writes[][2] = {{4, 0x60}, {4, 0x80}, {2, 0xff}, {4, 0x21}};
    for (int i = 0; i < 4; ++i) {
        assert((sound_in(&s, 0x388) & 0xe0) == 0);
        sound_out(&s, NULL, 0x388, writes[i][0], SDL_GetTicksNS());
        sound_out(&s, NULL, 0x389, writes[i][1], SDL_GetTicksNS());
    }
    int reads = 1;
    while ((sound_in(&s, 0x388) & 0xe0) != 0xc0)
        ++reads;
    assert(reads <= 200);
    sound_out(&s, NULL, 0x389, 0x80, SDL_GetTicksNS());
    assert((sound_in(&s, 0x388) & 0xe0) == 0);
}

/* One sample per interrupt. The last batch keeps its rate although the
   game slows the timer down before it is flushed. */
static void direct(void)
{
    enum { RATE = 5120, COUNT = 300 };
    static Sound s = {.pit_rate = RATE};
    uint64_t now = SDL_NS_PER_SECOND;
    for (int i = 0; i < COUNT; ++i, now += SDL_NS_PER_SECOND / RATE) {
        sound_out(&s, NULL, 0x22c, 0x10, now);
        sound_out(&s, NULL, 0x22c, 0x80, now);
    }
    assert(s.stream && s.lead && s.pending == COUNT % sizeof s.direct);
    s.pit_rate = 291;
    sound_flush(&s, now + 30 * SDL_NS_PER_MS);
    SDL_AudioSpec format;
    assert(!s.pending && SDL_GetAudioStreamFormat(s.stream, &format, NULL));
    assert(format.freq == RATE);
    // One sound without gaps, counted from the end of its first batch
    uint64_t first = SDL_NS_PER_SECOND + 127 * SDL_NS_PER_SECOND / RATE;
    assert(llabs((long long)(s.end - first - COUNT * SDL_NS_PER_SECOND / RATE)) < SDL_NS_PER_MS);
    sound_destroy(&s);
}

int main(void)
{
    direct();
    timing();
    detection();
}
