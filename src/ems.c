/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#include "ems.h"
#include <stdlib.h>
#include <string.h>

static void release(Ems *e, unsigned handle)
{
    uint8_t *base = e->handle[handle];
    for (int slot = 0; slot < 4; slot++)
        for (int i = 0; i < e->size[handle]; i++)
            if (e->mapped[slot] == base + i * EMS_PAGE)
                e->mapped[slot] = NULL;
    free(base);
    e->used -= e->size[handle];
    e->size[handle] = 0;
    e->handle[handle] = NULL;
}

void ems_close(Ems *e)
{
    for (unsigned i = 1; i < 32; i++)
        release(e, i);
}

/* Falcon banks altitude, object and voice data through four 16 KiB
   windows. Keep the CPU mapping stable across INT 67h calls. */
bool ems_int(Ems *e, uint8_t *mem, Regs *r)
{
    unsigned fn = r->ax >> 8, slot = r->ax & 255, id = r->dx;
    r->ax = slot;
    if ((fn == 0x44 || fn == 0x45) && (id >= 32 || !e->handle[id])) {
        r->ax |= 0x8300;
        return true;
    }
    switch (fn) {
    case 0x40:
        break;
    case 0x41:
        r->bx = EMS_SEG;
        break;
    case 0x42:
        r->dx = EMS_COUNT;
        r->bx = EMS_COUNT - e->used;
        break;
    case 0x43:
        for (id = 1; id < 32 && e->handle[id]; id++) {
        }
        if (id == 32)
            r->ax |= 0x8500;
        else if (!r->bx)
            r->ax |= 0x8900;
        else if (r->bx > EMS_COUNT - e->used || !(e->handle[id] = calloc(r->bx, EMS_PAGE)))
            r->ax |= 0x8800;
        else {
            e->size[id] = r->bx;
            e->used += r->bx;
            r->dx = id;
        }
        break;
    case 0x44: {
        if (slot >= 4) {
            r->ax |= 0x8b00;
            break;
        }
        if (r->bx >= e->size[id] && r->bx != 0xffff) {
            r->ax |= 0x8a00;
            break;
        }
        uint8_t *page = r->bx == 0xffff ? NULL : e->handle[id] + r->bx * EMS_PAGE;
        if (page == e->mapped[slot])
            break;
        uint8_t *frame = mem + EMS_SEG * 16 + slot * EMS_PAGE;
        if (e->mapped[slot])
            memcpy(e->mapped[slot], frame, EMS_PAGE);
        if (page)
            memcpy(frame, page, EMS_PAGE);
        e->mapped[slot] = page;
        break;
    }
    case 0x45:
        release(e, id);
        break;
    case 0x46:
        r->ax = 0x32;
        break;
    default:
        return false;
    }
    return true;
}
