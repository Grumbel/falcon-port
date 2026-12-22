/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <unicorn/unicorn.h>

typedef struct {
    FILE *file;
    unsigned segment, row, range, gear, detail, draws;
    unsigned count, cursor;
    bool directional;
    uint16_t groups[512];
} PlayerTrace;

void player_trace_block(PlayerTrace *t, uc_engine *cpu, const uint8_t *mem, uint32_t pc);
