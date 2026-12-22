/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#include "mission.h"
#include "replay.h"
#include <string.h>

/* Segments and offsets in the GOG FALCONCD.EXE */
enum {
    OVERLAY = 0x5eaf, // The code of the current screen
    MENU = 0x70a4,
    MENU_TOP = 0x14f2,      // First visible row of the mission list
    MENU_SELECTED = 0x13e0, // Highlighted row
    MENU_COUNT = 0x13de,
    MENU_LIST = 0x13fe, // Far pointer to names of 20 bytes
    MAP = 0x47d2,
    MAP_SQUADRON = 0x0132, // -1 for none
    STATE = 0x583e,
    STATE_LAST_SQUADRON = 0x1336, // Signed byte, -1 without any
    WARROOM = 0x65f8,
    WARROOM_FORMING = 0x00fc,
};

typedef enum { UNKNOWN, WAR_ROOM, RED_FLAG, CONFIRM, PILOTS, ARMAMENT } Screen;

enum {
    NOTHING,
    SKIP,
    FORM_SQUADRON,
    CHOOSE_INSIGNIA,
    SELECT_SQUADRON,
    OPEN_RED_FLAG,
    LOAD_MISSION,
    CONFIRM_LOAD,
    OPEN_PILOTS,
    OPEN_ARMAMENT,
    TAKE_OFF
};

/* Give up and leave the menus to the player. */
static const uint64_t time_limit = 120000;
static const uint64_t repeat_after = 2000;

bool mission_init(Mission *m, const char *name)
{
    size_t n = strlen(name);
    if (n > 4 && !SDL_strcasecmp(name + n - 4, ".RFM"))
        n -= 4;
    if (!n || n > 8)
        return false;
    memset(m, 0, sizeof *m);
    for (size_t i = 0; i < n; i++) {
        if (!SDL_isalnum((unsigned char)name[i]) && !strchr("_-$!~", name[i]))
            return false;
        m->list[i] = SDL_toupper((unsigned char)name[i]);
    }
    SDL_snprintf(m->name, sizeof m->name, "%s.RFM", m->list);
    return true;
}

void mission_opened(Mission *m, const char *name)
{
    if (!mission_active(m))
        return;
    /* The step worked and the next screen is loading. Release the button
       before that screen takes it for a click on its own controls, and do
       not repeat the step however long this takes. */
    for (unsigned i = m->read; i < m->count; i++)
        m->queue[i].ms = 0;
    if (m->answered != SKIP)
        m->repeat = m->now + repeat_after;
    if (!strcmp(name, m->name))
        m->loaded = true;
    else if (m->loaded && !strncmp(name, "MEDIA/ANM", 9))
        m->movie = true;
    else if (m->loaded && !strcmp(name, "GMDATA"))
        m->flying = true;
}

/* All screens share one overlay segment. The return addresses on the stack
   tell which one waits for input. Check the call in front of the address,
   as another overlay can have different code there. */
static Screen find_screen(uc_engine *cpu, const uint8_t *mem)
{
    static const struct {
        uint16_t ip;
        uint8_t call[5];
        Screen screen;
    } waits[] = {
        {0x0387, {0x9a, 0x03, 0x00, 0x9a, 0x37}, RED_FLAG},
        {0x073a, {0x9a, 0x53, 0x2a, 0xaf, 0x5e}, CONFIRM},
        {0x02b6, {0x9a, 0x03, 0x00, 0x9a, 0x37}, PILOTS},
        {0x03bd, {0x9a, 0x03, 0x00, 0x9a, 0x37}, ARMAMENT},
    };
    // Start of the loop that animates the war room until an input
    static const uint8_t war_room[] = {0x9a, 0x0a, 0x00, 0x97, 0x63, 0x9a, 0xc3, 0x00, 0x84, 0x39};
    const uint8_t *code = mem + addr(OVERLAY, 0);
    uint16_t ss, bp;
    uc_reg_read(cpu, UC_X86_REG_SS, &ss);
    uc_reg_read(cpu, UC_X86_REG_BP, &bp);
    for (int i = 0; i < 16 && bp && bp < 0xfffa; i++) {
        const uint8_t *frame = mem + addr(ss, bp);
        uint16_t ip = word(frame + 2);
        if (word(frame + 4) == OVERLAY) {
            for (size_t w = 0; w < SDL_arraysize(waits); w++)
                if (ip == waits[w].ip && !memcmp(code + ip - 5, waits[w].call, 5))
                    return waits[w].screen;
            if (ip > 0x702 && ip < 0x988 && !memcmp(code + 0x702, war_room, sizeof war_room))
                return WAR_ROOM;
        }
        if (word(frame) <= bp)
            break;
        bp = word(frame);
    }
    return UNKNOWN;
}

/* Highlight the mission in the list, as the scroll arrows would. */
static bool select_mission(const Mission *m, uint8_t *mem)
{
    uint8_t *menu = mem + addr(MENU, 0);
    uint32_t list = addr(word(menu + MENU_LIST + 2), word(menu + MENU_LIST));
    unsigned count = word(menu + MENU_COUNT);
    for (unsigned i = 0; i < count && list + 20 * (i + 1) <= RAM; i++)
        if (!strncmp((const char *)mem + list + 20 * i, m->list, sizeof m->list)) {
            put(menu + MENU_SELECTED, i);
            put(menu + MENU_TOP, i < 3 ? 0 : i - 3);
            return true;
        }
    return false;
}

static void push(Mission *m, uint64_t ms, SDL_Event event)
{
    m->queue[m->count].ms = ms;
    m->queue[m->count++].event = event;
}

static void tap(Mission *m, uint64_t ms, SDL_Window *window, SDL_Scancode key)
{
    push(m, ms, event_key(window, key, true));
    push(m, ms + 60, event_key(window, key, false));
}

static void click(Mission *m, uint64_t ms, SDL_Window *window, unsigned x, unsigned y)
{
    push(m, ms, event_move(window, x, y));
    push(m, ms + 50, event_button(window, SDL_BUTTON_LEFT, true));
    push(m, ms + 150, event_button(window, SDL_BUTTON_LEFT, false));
}

static int next_step(Mission *m, uc_engine *cpu, const uint8_t *mem)
{
    Screen screen = find_screen(cpu, mem);
    m->menu |= screen != UNKNOWN;
    switch (screen) {
    case WAR_ROOM:
        if (mem[addr(WARROOM, WARROOM_FORMING)])
            return CHOOSE_INSIGNIA;
        if (word(mem + addr(MAP, MAP_SQUADRON)) != 0xffff)
            return OPEN_RED_FLAG;
        return mem[addr(STATE, STATE_LAST_SQUADRON)] & 0x80 ? FORM_SQUADRON : SELECT_SQUADRON;
    case RED_FLAG:
        return m->loaded ? OPEN_PILOTS : LOAD_MISSION;
    case CONFIRM:
        return CONFIRM_LOAD;
    case PILOTS:
        return OPEN_ARMAMENT;
    case ARMAMENT:
        return TAKE_OFF;
    case UNKNOWN:
        break;
    }
    return !m->menu || m->movie ? SKIP : NOTHING;
}

bool mission_next(Mission *m, uc_engine *cpu, uint8_t *mem, uint64_t ms, SDL_Window *window,
                  SDL_Event *event)
{
    if (!mission_active(m))
        return false;
    m->now = ms;
    if (m->read == m->count) {
        m->read = m->count = 0;
        if (m->flying) { // Nothing is held any more.
            m->name[0] = 0;
            return false;
        }
        if (ms > time_limit) {
            fprintf(stderr, "Cannot find the way to %s, continue by hand.\n", m->name);
            m->name[0] = 0;
            return false;
        }
        int step = next_step(m, cpu, mem);
        if (step == NOTHING || (step == m->answered && ms < m->repeat))
            return false;
        m->answered = step;
        m->repeat = ms + (step == SKIP ? 250 : repeat_after);
        switch (step) {
        case SKIP:
            tap(m, ms, window, SDL_SCANCODE_ESCAPE);
            break;
        case FORM_SQUADRON:
            click(m, ms, window, 293, 172);
            break;
        case CHOOSE_INSIGNIA:
            click(m, ms, window, 290, 143);
            break;
        case SELECT_SQUADRON:
            click(m, ms, window, 293, 143);
            break;
        case OPEN_RED_FLAG:
            click(m, ms, window, 221, 143);
            break;
        case LOAD_MISSION:
            if (!select_mission(m, mem)) {
                fprintf(stderr, "The game does not list %s, continue by hand.\n", m->name);
                m->name[0] = 0;
                return false;
            }
            click(m, ms, window, 253, 91);
            break;
        case CONFIRM_LOAD:
            tap(m, ms, window, SDL_SCANCODE_Y);
            break;
        case OPEN_PILOTS:
        case OPEN_ARMAMENT:
            click(m, ms, window, 253, 187);
            break;
        case TAKE_OFF:
            click(m, ms, window, 255, 123);
            break;
        }
    }
    if (ms < m->queue[m->read].ms)
        return false;
    *event = m->queue[m->read++].event;
    return true;
}
