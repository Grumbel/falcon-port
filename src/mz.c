/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */

#include "mz.h"

#include <string.h>

static unsigned read_word(const uint8_t *data)
{
    return data[0] | ((unsigned)data[1] << 8);
}

const char *mz_load(const uint8_t *file, size_t size, uint16_t load_segment, uint8_t *image,
                    size_t capacity, MzEntry *entry)
{
    if (size < 28 || memcmp(file, "MZ", 2) != 0)
        return "Expected an MZ executable";
    unsigned pages = read_word(file + 4), tail = read_word(file + 2);
    if (!pages || tail >= 512)
        return "Invalid MZ file size";
    size_t end = (size_t)(pages - 1) * 512 + (tail ? tail : 512);
    size_t header = (size_t)read_word(file + 8) * 16;
    size_t table = read_word(file + 24), count = read_word(file + 6);
    if (end > size || header < 28 || header > end || table > header ||
        count > (header - table) / 4 || (count && table < 28))
        return "Invalid MZ header or relocation table";

    size_t length = end - header;
    unsigned cs = read_word(file + 22), ip = read_word(file + 20);
    unsigned ss = read_word(file + 14), sp = read_word(file + 16);
    /* DOS zero-fills the last partial image paragraph and extra memory. */
    size_t allocation = (length + 15) / 16 * 16 + (size_t)read_word(file + 10) * 16;
    if (allocation > capacity || load_segment < 0x10 || cs + load_segment > UINT16_MAX ||
        ss + load_segment > UINT16_MAX || (size_t)cs * 16 + ip >= length ||
        (size_t)ss * 16 + sp > allocation)
        return "Invalid or oversized MZ load image";
    memcpy(image, file + header, length);
    memset(image + length, 0, allocation - length);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *record = file + table + i * 4;
        size_t offset = (size_t)read_word(record + 2) * 16 + read_word(record);
        if (offset >= length || length - offset < 2)
            return "Invalid MZ relocation target";
        unsigned value = read_word(image + offset) + load_segment;
        image[offset] = (uint8_t)value;
        image[offset + 1] = (uint8_t)(value >> 8);
    }
    *entry = (MzEntry){.cs = cs + load_segment,
                       .ip = ip,
                       .ss = ss + load_segment,
                       .sp = sp,
                       .psp = load_segment - 0x10,
                       .image_size = length,
                       .relocations = count};
    return NULL;
}
