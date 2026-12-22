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
    bool directional, failed, pending;
    uint16_t groups[512];
    unsigned source, used;
    uint16_t packets[8192];
} PlayerTrace;

void player_trace_block(PlayerTrace *t, uc_engine *cpu, const uint8_t *mem, const uint8_t dac[768],
                        uint32_t pc);
