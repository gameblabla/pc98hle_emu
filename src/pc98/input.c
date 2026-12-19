#include "pc98/pc98.h"

#include <string.h>

enum {
    BIOS_KEY_BITMAP = 0x052A,
    BIOS_KEY_BYTES = 16,
    KEY_DATA_PORT = 0x0041,
    KEY_STATUS_PORT = 0x0043,
    KEY_RX_READY = 0x02,
    KEY_TX_READY = 0x05,
    KEY_QUEUE_MASK = 31,
    CAPS_KEY = 0x71,
    KANA_KEY = 0x72,
    MOUSE_DATA_PORT = 0x7FD9,
    MOUSE_PORT_B = 0x7FDB,
    MOUSE_PORT_C = 0x7FDD,
    MOUSE_CONTROL_PORT = 0x7FDF,
    MOUSE_RATE_PORT = 0xBFDB,
    MOUSE_LEFT_BIT = 0x80,
    MOUSE_MIDDLE_BIT = 0x40,
    MOUSE_RIGHT_BIT = 0x20,
};

typedef struct KeyMap {
    unsigned sym;
    u8 code;
} KeyMap;

static const KeyMap key_map[] = {
    { SDLK_ESCAPE, 0x00 },
    { SDLK_1, 0x01 }, { SDLK_2, 0x02 }, { SDLK_3, 0x03 },
    { SDLK_4, 0x04 }, { SDLK_5, 0x05 }, { SDLK_6, 0x06 },
    { SDLK_7, 0x07 }, { SDLK_8, 0x08 }, { SDLK_9, 0x09 },
    { SDLK_0, 0x0A }, { SDLK_MINUS, 0x0B }, { SDLK_EQUALS, 0x0C },
    { SDLK_BACKSLASH, 0x0D }, { SDLK_BACKSPACE, 0x0E }, { SDLK_TAB, 0x0F },
    { SDLK_q, 0x10 }, { SDLK_w, 0x11 }, { SDLK_e, 0x12 },
    { SDLK_r, 0x13 }, { SDLK_t, 0x14 }, { SDLK_y, 0x15 },
    { SDLK_u, 0x16 }, { SDLK_i, 0x17 }, { SDLK_o, 0x18 },
    { SDLK_p, 0x19 }, { SDLK_BACKQUOTE, 0x1A },
    { SDLK_LEFTBRACKET, 0x1B }, { SDLK_RETURN, 0x1C },
    { SDLK_a, 0x1D }, { SDLK_s, 0x1E }, { SDLK_d, 0x1F },
    { SDLK_f, 0x20 }, { SDLK_g, 0x21 }, { SDLK_h, 0x22 },
    { SDLK_j, 0x23 }, { SDLK_k, 0x24 }, { SDLK_l, 0x25 },
    { SDLK_SEMICOLON, 0x26 }, { SDLK_QUOTE, 0x27 },
    { SDLK_RIGHTBRACKET, 0x28 },
    { SDLK_z, 0x29 }, { SDLK_x, 0x2A }, { SDLK_c, 0x2B },
    { SDLK_v, 0x2C }, { SDLK_b, 0x2D }, { SDLK_n, 0x2E },
    { SDLK_m, 0x2F }, { SDLK_COMMA, 0x30 }, { SDLK_PERIOD, 0x31 },
    { SDLK_SLASH, 0x32 }, { SDLK_SPACE, 0x34 },
    { SDLK_PAGEDOWN, 0x36 }, { SDLK_PAGEUP, 0x37 },
    { SDLK_INSERT, 0x38 }, { SDLK_DELETE, 0x39 },
    { SDLK_UP, 0x3A }, { SDLK_LEFT, 0x3B },
    { SDLK_RIGHT, 0x3C }, { SDLK_DOWN, 0x3D }, { SDLK_HOME, 0x3E },
    { SDLK_END, 0x3F }, { SDLK_KP_MINUS, 0x40 }, { SDLK_KP_DIVIDE, 0x41 },
    { SDLK_KP7, 0x42 }, { SDLK_KP8, 0x43 }, { SDLK_KP9, 0x44 },
    { SDLK_KP_MULTIPLY, 0x45 },
    { SDLK_KP4, 0x46 }, { SDLK_KP5, 0x47 }, { SDLK_KP6, 0x48 },
    { SDLK_KP_PLUS, 0x49 },
    { SDLK_KP1, 0x4A }, { SDLK_KP2, 0x4B }, { SDLK_KP3, 0x4C },
    { SDLK_KP_EQUALS, 0x4D }, { SDLK_KP0, 0x4E },
    { SDLK_KP_PERIOD, 0x50 }, { SDLK_LSUPER, 0x51 },
    { SDLK_RSUPER, 0x35 }, { SDLK_KP_ENTER, 0x1C },
    { SDLK_PAUSE, 0x60 }, { SDLK_PRINT, 0x61 },
    { SDLK_F1, 0x62 }, { SDLK_F2, 0x63 }, { SDLK_F3, 0x64 },
    { SDLK_F4, 0x65 }, { SDLK_F5, 0x66 }, { SDLK_F6, 0x67 },
    { SDLK_F7, 0x68 }, { SDLK_F8, 0x69 }, { SDLK_F9, 0x6A },
    { SDLK_F10, 0x6B },
    { SDLK_LSHIFT, 0x70 }, { SDLK_RSHIFT, 0x70 },
    { SDLK_LALT, 0x73 }, { SDLK_RALT, 0x73 },
    { SDLK_LCTRL, 0x74 }, { SDLK_RCTRL, 0x74 },
};

static int key_down(const PC98 *m, u8 code){
    u32 addr = BIOS_KEY_BITMAP + (u32)(code >> 3);
    return (m->mem[addr] & (u8)(1u << (code & 7u))) != 0;
}

void pc98_set_keycode(PC98 *m, u8 code, enum PC98KeyState state){
    u32 group = code >> 3;
    u32 addr = BIOS_KEY_BITMAP + group;
    if(addr >= BIOS_KEY_BITMAP + BIOS_KEY_BYTES){
        return;
    }

    u8 mask = (u8)(1u << (code & 7u));
    if(state == PC98_KEY_DOWN){
        m->mem[addr] |= mask;
        if(group < PC98_KEY_GROUP_COUNT){
            m->key_groups[group] |= mask;
        }
        return;
    }

    m->mem[addr] &= (u8)~mask;
    if(group < PC98_KEY_GROUP_COUNT){
        m->key_groups[group] &= (u8)~mask;
    }
}

static void key_load(PC98 *m){
    if(m->key_uart_ready || m->key_queue_read == m->key_queue_write){
        return;
    }

    m->key_uart_data = m->key_queue[m->key_queue_read];
    m->key_queue_read = (u8)((m->key_queue_read + 1u) & KEY_QUEUE_MASK);
    m->key_uart_ready = 1;
    m->pic_irr[0] |= KEY_RX_READY;
}

void pc98_key_event(PC98 *m, u8 code, enum PC98KeyState state){
    if(key_down(m, code) == (state == PC98_KEY_DOWN)){
        return;
    }

    pc98_set_keycode(m, code, state);
    if(state == PC98_KEY_DOWN){
        m->bios_key_scan = code;
        m->bios_key_ready = 1;
    }
    u8 next = (u8)((m->key_queue_write + 1u) & KEY_QUEUE_MASK);
    if(next == m->key_queue_read){
        return;
    }

    m->key_queue[m->key_queue_write] = (u8)(code |
        (state == PC98_KEY_UP ? 0x80u : 0u));
    m->key_queue_write = next;
    key_load(m);
}

void pc98_mouse_move(PC98 *m, int x, int y){
    m->mouse_x += x;
    m->mouse_y += y;
}

void pc98_mouse_button(PC98 *m, enum PC98MouseButton button,
                       enum PC98KeyState state){
    static const u8 bits[] = {
        MOUSE_LEFT_BIT,
        MOUSE_MIDDLE_BIT,
        MOUSE_RIGHT_BIT,
    };
    if((unsigned)button >= sizeof(bits)){
        return;
    }

    if(state == PC98_KEY_DOWN){
        m->mouse_buttons &= (u8)~bits[button];
        return;
    }

    m->mouse_buttons |= bits[button];
}

void pc98_input_reset(PC98 *m){
    memset(m->mem + BIOS_KEY_BITMAP, 0, BIOS_KEY_BYTES);
    m->key_uart_data = 0xFF;
    m->key_uart_mode = 0x5E;
    m->key_uart_cmd = 0;
    m->key_uart_ready = 0;
    m->key_uart_mode_pending = 1;
    m->key_queue_read = 0;
    m->key_queue_write = 0;
    m->host_caps_down = 0;
    m->host_kana_down = 0;
    m->mouse_buttons = MOUSE_LEFT_BIT | MOUSE_MIDDLE_BIT | MOUSE_RIGHT_BIT;
    m->mouse_port_c = 0xF0;
    m->mouse_mode = 0x93;
    m->mouse_rate = 0;
}

static void mouse_port_c(PC98 *m, u8 value){
    if((value & 0x80u) && !(m->mouse_port_c & 0x80u)){
        m->mouse_latch_x = (i8)m->mouse_x;
        m->mouse_latch_y = (i8)m->mouse_y;
        m->mouse_x = 0;
        m->mouse_y = 0;
    }

    m->mouse_port_c = value;
    if(value & 0x10u){
        m->mouse_next_irq_cycle = 0;
    }
}

int pc98_input_port_read(PC98 *m, u16 port, u8 *value){
    switch(port){
    case KEY_DATA_PORT:
        *value = m->key_uart_data;
        m->key_uart_ready = 0;
        m->pic_irr[0] &= (u8)~KEY_RX_READY;
        key_load(m);
        return 1;
    case KEY_STATUS_PORT:
        *value = (u8)(KEY_TX_READY | (m->key_uart_ready ? KEY_RX_READY : 0u));
        return 1;
    case MOUSE_DATA_PORT: {
        u8 select = (u8)((m->mouse_port_c >> 5u) & 3u);
        i8 delta = select >= 2u ? m->mouse_latch_y : m->mouse_latch_x;
        *value = (u8)(m->mouse_buttons |
            (((u8)delta >> ((select & 1u) * 4u)) & 0x0Fu));
        return 1;
    }
    case MOUSE_PORT_B:
        *value = (m->mouse_mode & 0x02u) ? 0x40u : m->mouse_port_b;
        return 1;
    case MOUSE_PORT_C:
        *value = m->mouse_port_c;
        return 1;
    default:
        return 0;
    }
}

int pc98_input_port_write(PC98 *m, u16 port, u8 value){
    switch(port){
    case KEY_DATA_PORT:
        return 1;
    case KEY_STATUS_PORT:
        if(m->key_uart_mode_pending){
            m->key_uart_mode = value;
            m->key_uart_mode_pending = 0;
            return 1;
        }
        if(value & 0x40u){
            m->key_uart_mode_pending = 1;
        }
        if(value & 0x10u){
            m->key_uart_ready = 0;
        }
        m->key_uart_cmd = value;
        return 1;
    case MOUSE_DATA_PORT:
        m->mouse_port_a = value;
        return 1;
    case MOUSE_PORT_B:
        m->mouse_port_b = value;
        return 1;
    case MOUSE_PORT_C:
        mouse_port_c(m, value);
        return 1;
    case MOUSE_CONTROL_PORT:
        if(value & 0x80u){
            m->mouse_mode = value;
            return 1;
        }
        u8 bit = (u8)(1u << ((value >> 1u) & 7u));
        mouse_port_c(m, (u8)((m->mouse_port_c & (u8)~bit) |
            ((value & 1u) ? bit : 0u)));
        return 1;
    case MOUSE_RATE_PORT:
        m->mouse_rate = value & 3u;
        m->mouse_next_irq_cycle = 0;
        return 1;
    default:
        return 0;
    }
}

static void update_groups(PC98 *m){
    memcpy(m->key_groups, m->mem + BIOS_KEY_BITMAP,
           sizeof(m->key_groups));
}

static enum PC98MouseButton get_mouse_button(u8 button){
    if(button == SDL_BUTTON_MIDDLE){
        return PC98_MOUSE_MIDDLE;
    }
    if(button == SDL_BUTTON_RIGHT){
        return PC98_MOUSE_RIGHT;
    }
    return PC98_MOUSE_LEFT;
}

static void update_lock(PC98 *m, const Uint8 *keys, int count, unsigned sym,
                        u8 code, u8 *was_down){
    int host_down = sym < (unsigned)count && keys[sym];
    if(host_down && !*was_down){
        enum PC98KeyState state = key_down(m, code) ?
            PC98_KEY_UP : PC98_KEY_DOWN;
        pc98_key_event(m, code, state);
    }

    *was_down = host_down;
}

void pc98_poll_input(PC98 *m){
    int key_count = 0;
    Uint8 *keys = SDL_GetKeyState(&key_count);
    if(keys){
        /* PC-98 Caps and Kana report latched states, not key release. */
        update_lock(m, keys, key_count, SDLK_CAPSLOCK, CAPS_KEY,
                    &m->host_caps_down);
        update_lock(m, keys, key_count, SDLK_SCROLLOCK, KANA_KEY,
                    &m->host_kana_down);

        for(unsigned i = 0; i < sizeof(key_map) / sizeof(key_map[0]); i++){
            int duplicate = 0;
            for(unsigned j = 0; j < i; j++){
                if(key_map[j].code == key_map[i].code){
                    duplicate = 1;
                    break;
                }
            }
            if(duplicate){
                continue;
            }

            enum PC98KeyState state = PC98_KEY_UP;
            for(unsigned j = i; j < sizeof(key_map) / sizeof(key_map[0]); j++){
                if(key_map[j].code != key_map[i].code){
                    continue;
                }
                if(key_map[j].sym < (unsigned)key_count && keys[key_map[j].sym]){
                    state = PC98_KEY_DOWN;
                    break;
                }
            }
            pc98_key_event(m, key_map[i].code, state);
        }
    }

    update_groups(m);
    SDL_Event event;
    while(SDL_PollEvent(&event)){
        if(event.type == SDL_QUIT){
            m->running = 0;
            continue;
        }
        if(event.type == SDL_MOUSEMOTION){
            pc98_mouse_move(m, event.motion.xrel, event.motion.yrel);
            continue;
        }
        if(event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP){
            enum PC98KeyState state = event.type == SDL_MOUSEBUTTONDOWN ?
                PC98_KEY_DOWN : PC98_KEY_UP;
            pc98_mouse_button(m, get_mouse_button(event.button.button), state);
            continue;
        }
        if(event.type != SDL_KEYDOWN){
            continue;
        }
        if(event.key.keysym.sym == SDLK_F12){
            m->running = 0;
            continue;
        }
        if(event.key.keysym.unicode){
            m->last_key_ascii = (u8)event.key.keysym.unicode;
        } else if(event.key.keysym.sym == SDLK_RETURN){
            m->last_key_ascii = '\r';
        }
    }
}
