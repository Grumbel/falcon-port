/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#pragma once
#include "dos.h"

enum { EMS_PAGE = 16384, EMS_COUNT = 256, EMS_SEG = 0xe000 };
typedef struct {
    uint8_t *handle[32];
    uint16_t size[32], used;
    uint8_t *mapped[4];
} Ems;
bool ems_int(Ems *ems, uint8_t *mem, Regs *r);
void ems_close(Ems *ems);
