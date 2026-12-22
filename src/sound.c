/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "sound.h"
#include "clock.h"

static uint64_t fm_duration(unsigned frames)
{
    return frames * SDL_NS_PER_SECOND / FM_RATE;
}

static void next_write(Sound *s)
{
    const FmWrite *w = &s->writes[s->write_read++ % FM_WRITES];
    OPL3_WriteRegBuffered(&s->chip, w->reg, w->data);
}

/* The device asks for a whole period at once. Play what the guest wrote
   during an earlier period of that length, each write in its place, or
   all notes would start at the borders of the periods. */
void sound_mix_fm(Sound *s, int16_t *samples, unsigned frames, uint64_t now)
{
    const uint64_t slack = 10 * SDL_NS_PER_MS, period = fm_duration(frames);
    uint64_t ideal = now - SDL_min(now, period + slack);
    // The clocks drift apart, and the size of the period can change.
    if (s->fm_time + period > now || s->fm_time + 3 * slack < ideal)
        s->fm_time = ideal;
    for (unsigned done = 0; done < frames;) {
        uint64_t at = s->fm_time + fm_duration(done);
        while (s->write_read != s->write_end && s->writes[s->write_read % FM_WRITES].time <= at)
            next_write(s);
        unsigned count = frames - done;
        if (s->write_read != s->write_end) {
            uint64_t wait = s->writes[s->write_read % FM_WRITES].time - at;
            count = SDL_min(count, wait * FM_RATE / SDL_NS_PER_SECOND + 1);
        }
        OPL3_GenerateStream(&s->chip, samples + 2 * done, count);
        done += count;
    }
    s->fm_time += period;
}

/* SDL holds the lock of the stream. */
static void SDLCALL mix_fm(void *arg, SDL_AudioStream *stream, int bytes, int total)
{
    (void)total;
    static int16_t samples[2 * 4096];
    uint64_t now = SDL_GetTicksNS();
    while (bytes > 0) {
        int frames = SDL_min((bytes + 3) / 4, 4096);
        sound_mix_fm(arg, samples, frames, now);
        if (!SDL_PutAudioStreamData(stream, samples, frames * 4))
            break;
        bytes -= frames * 4;
        now += fm_duration(frames);
    }
}

void sound_write_fm(Sound *s, uint8_t reg, uint8_t data, uint64_t now)
{
    if (s->write_end - s->write_read == FM_WRITES)
        next_write(s); // Early rather than never
    s->writes[s->write_end++ % FM_WRITES] = (FmWrite){now, reg, data};
}

static void adlib(Sound *s, uint8_t data, uint64_t now)
{
    if (s->reg == 2)
        s->timer = data;
    if (s->reg == 4) {
        s->overflow = (data & 0xc1) == 1 ? now + (256 - s->timer) * 80000 : 0;
        s->timer_reads = 0;
        return;
    }
    if (!s->fm_attempted) {
        s->fm_attempted = true;
        SDL_AudioSpec format = {.format = SDL_AUDIO_S16, .channels = 2, .freq = FM_RATE};
        OPL3_Reset(&s->chip, format.freq);
        if (SDL_InitSubSystem(SDL_INIT_AUDIO))
            s->fm =
                SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, mix_fm, s);
        if (s->fm)
            SDL_ResumeAudioStreamDevice(s->fm);
        else
            SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "AdLib output unavailable: %s", SDL_GetError());
    }
    if (!s->fm)
        return;
    SDL_LockAudioStream(s->fm);
    sound_write_fm(s, s->reg, data, SDL_GetTicksNS());
    SDL_UnlockAudioStream(s->fm);
}

static bool open_pcm(Sound *sound, int rate)
{
    if (!sound->audio_attempted) {
        sound->audio_attempted = true;
        SDL_AudioSpec format = {.format = SDL_AUDIO_U8, .channels = 1, .freq = rate};
        if (SDL_InitSubSystem(SDL_INIT_AUDIO))
            sound->stream =
                SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, NULL, NULL);
        if (sound->stream) {
            /* Two device periods absorb the lateness of the interrupt that
               starts the next block. */
            SDL_AudioSpec device;
            int frames;
            if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(sound->stream), &device,
                                         &frames) &&
                device.freq > 0)
                sound->lead = 2 * (uint64_t)frames * SDL_NS_PER_SECOND / (uint64_t)device.freq;
            sound->lead = SDL_clamp(sound->lead, 20 * SDL_NS_PER_MS, 100 * SDL_NS_PER_MS);
            SDL_ResumeAudioStreamDevice(sound->stream);
        } else
            SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "Sound Blaster output unavailable: %s",
                        SDL_GetError());
    }
    if (!sound->stream)
        return false;

    SDL_AudioSpec format = {.format = SDL_AUDIO_U8, .channels = 1, .freq = rate};
    return SDL_SetAudioStreamFormat(sound->stream, &format, NULL);
}

/* The game starts the next block from the interrupt for the previous one,
   which the host delivers slightly late, and a block can be shorter than a
   device period. A new sound therefore starts after a lead of silence, and
   a block that continues the previous one counts from the end of the queued
   audio, so playback stays that far ahead of the device instead of falling
   behind on every block. */
static void schedule(Sound *sound, unsigned samples, unsigned rate, uint64_t now)
{
    bool continues = sound->end && now - SDL_min(now, sound->end) < sound->lead;
    sound->end = (continues ? sound->end : now) + samples * SDL_NS_PER_SECOND / rate;
    if (continues)
        return;
    uint8_t silence[4096];
    unsigned padding = (unsigned)(sound->lead * rate / SDL_NS_PER_SECOND);
    SDL_memset(silence, 0x80, sizeof(silence));
    for (unsigned count; padding; padding -= count) {
        count = SDL_min(padding, (unsigned)sizeof(silence));
        if (!SDL_PutAudioStreamData(sound->stream, silence, (int)count))
            return;
    }
}

/* Falcon's direct DAC driver sends one byte per PIT interrupt. Batch
   these separately from DMA blocks and drain the tail on silence. The
   game has slowed the PIT down again by then. */
void sound_flush(Sound *s, uint64_t now)
{
    if (!s->pending)
        return;
    bool last = now - s->last_sample > 20 * SDL_NS_PER_MS;
    if (s->pending < sizeof s->direct && !last)
        return;
    if (open_pcm(s, s->direct_rate)) {
        schedule(s, s->pending, s->direct_rate, s->last_sample);
        SDL_PutAudioStreamData(s->stream, s->direct, s->pending);
        if (last)
            SDL_FlushAudioStream(s->stream);
    }
    s->pending = 0;
}

static void queue_dma(Sound *sound, uc_engine *cpu, unsigned samples)
{
    unsigned remaining = SDL_min(samples, (unsigned)sound->dma_count + 1);
    uint16_t offset = sound->dma_address;
    uint32_t page = (uint32_t)sound->dma_page << 16;
    uint8_t buffer[4096];
    while (remaining) {
        unsigned count = SDL_min(remaining, (unsigned)sizeof(buffer));
        count = SDL_min(count, 0x10000u - offset);
        if (uc_mem_read(cpu, page | offset, buffer, count) != UC_ERR_OK ||
            !SDL_PutAudioStreamData(sound->stream, buffer, (int)count))
            return;
        offset = (uint16_t)(offset + count);
        remaining -= count;
    }
}

static void start_dma(Sound *sound, uc_engine *cpu, unsigned samples, uint64_t now)
{
    if (open_pcm(sound, sound->rate)) {
        schedule(sound, samples, sound->rate, now);
        queue_dma(sound, cpu, samples);
        sound->deadline = sound->end;
    } else
        sound->deadline = now + samples * SDL_NS_PER_SECOND / sound->rate;
}

void sound_repeat(Sound *sound, uc_engine *cpu, uint64_t now)
{
    if (sound->repeat && !sound->paused && !sound->deadline)
        start_dma(sound, cpu, sound->block_samples, now);
}

static void dsp_write(Sound *sound, uc_engine *cpu, uint8_t value, uint64_t now)
{
    if (!sound->arguments) {
        sound->command = value;
        switch (value) {
        case 0x14:
        case 0x48:
            sound->arguments = 2;
            break;
        case 0x1c:
            sound->repeat = true;
            sound->paused = false;
            start_dma(sound, cpu, sound->block_samples, now);
            break;
        case 0x10:
        case 0x40:
            sound->arguments = 1;
            break;
        case 0xd0:
            sound->paused = true;
            sound->deadline = 0;
            sound->end = 0;
            if (sound->stream)
                SDL_ClearAudioStream(sound->stream);
            break;
        case 0xd4:
            sound->paused = false;
            sound_repeat(sound, cpu, now);
            break;
        case 0xda:
            sound->repeat = false;
            break;
        case 0xe1:
            sound->response[0] = 1;
            sound->response[1] = 2;
            sound->responses = 2;
            break;
        case 0xf2:
            sound->deadline = now;
            break;
        }
        return;
    }

    if (sound->command == 0x10) {
        sound->direct[sound->pending++] = value;
        sound->last_sample = now;
        sound->direct_rate = sound->pit_rate;
        sound_flush(sound, now);
    } else if (sound->command == 0x40) {
        sound->rate = 1000000 / (256 - value);
    } else if (sound->arguments == 2) {
        sound->length = value;
    } else {
        unsigned samples = 1 + sound->length + ((unsigned)value << 8);
        if (sound->command == 0x48) {
            sound->block_samples = samples;
        } else {
            sound->repeat = false;
            sound->paused = false;
            start_dma(sound, cpu, samples, now);
        }
    }
    --sound->arguments;
}

unsigned sound_in(Sound *sound, unsigned port)
{
    if (port == 0x388 || port == 0x228 || port == 0x220) {
        /* The game looks for an AdLib by reading the status 200 times while
           a timer of 80 us runs. A read took at least a microsecond on the
           ISA bus and is faster here, which left the game without music. */
        if (!sound->overflow)
            return 6;
        uint64_t reads = ++sound->timer_reads * SDL_NS_PER_US;
        return clock_ns() + reads >= sound->overflow ? 0xc6 : 6;
    }
    if (port == 0x22e)
        return sound->responses ? 0x80 : 0;
    if (port == 0x22a && sound->responses)
        return sound->response[--sound->responses];
    return 0;
}

void sound_out(Sound *sound, uc_engine *cpu, unsigned port, uint8_t value, uint64_t now)
{
    switch (port) {
    case 0x388:
    case 0x220:
    case 0x228:
        sound->reg = value;
        break;
    case 0x389:
    case 0x221:
    case 0x229:
        adlib(sound, value, now);
        break;
    case 0x02:
    case 0x03: {
        uint16_t *word = port == 0x02 ? &sound->dma_address : &sound->dma_count;
        if (sound->dma_high)
            *word = (uint16_t)((*word & 0xff) | (value << 8));
        else
            *word = (uint16_t)((*word & 0xff00) | value);
        sound->dma_high = !sound->dma_high;
        break;
    }
    case 0x0c:
        sound->dma_high = false;
        break;
    case 0x83:
        sound->dma_page = value;
        break;
    case 0x226:
        if (value & 1) {
            sound->reset = true;
            sound->pending = 0;
            sound->arguments = 0;
            sound->repeat = false;
            sound->paused = false;
            sound->responses = 0;
            sound->deadline = 0;
            sound->end = 0;
            if (sound->stream)
                SDL_ClearAudioStream(sound->stream);
        } else if (sound->reset) {
            sound->reset = false;
            sound->response[0] = 0xaa;
            sound->responses = 1;
        }
        break;
    case 0x22c:
        dsp_write(sound, cpu, value, now);
        break;
    }
}

void sound_destroy(Sound *sound)
{
    if (sound->fm)
        SDL_DestroyAudioStream(sound->fm);
    if (sound->stream)
        SDL_DestroyAudioStream(sound->stream);
}
