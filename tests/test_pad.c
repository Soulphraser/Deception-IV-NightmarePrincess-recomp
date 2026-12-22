/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Pad mapping: the keyboard layout and the gamepad's Back button. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/runtime_pad.c"

int deception_gpu_overlay_captures_input(void) { return 0; }
int deception_skip_intro(void) { return 0; }
int deception_game_fps(void) { return 30; }
int deception_display_settings_is_open(void) { return 0; }
void deception_display_settings_open(void) {}
void deception_exit_prompt_open(void) {}
int deception_gpu_stick_deadzone(void) { return 0; }
int deception_gpu_vibration(void) { return 100; }
void deception_gpu_controller(int family) { (void)family; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    (void)table; (void)count; (void)name;
    return 0;
}

static bool keys[SDL_SCANCODE_COUNT];

/* The keyboard's contribution to a neutral pad with the keys in `held` down. */
static PadData press(const SDL_Scancode *held, size_t count) {
    memset(keys,0,sizeof(keys));
    for (size_t i=0;i<count;++i) keys[held[i]]=true;
    PadData d;
    memset(&d,0,sizeof(d));
    d.left_x=d.left_y=d.right_x=d.right_y=128;
    sample_keyboard(&d,keys);
    return d;
}
static PadData press1(SDL_Scancode key) { return press(&key,1); }

static size_t sources_of(const ButtonMap *map, uint32_t ps) {
    size_t n=0;
    for (size_t i=0;i<map->count;++i) n+=map->entries[i].ps==ps;
    return n;
}

static void test_default_keyboard(void) {
    assert(press1(SDL_SCANCODE_SPACE).buttons==BTN_CROSS);
    assert(press1(SDL_SCANCODE_RETURN).buttons==BTN_CROSS);
    assert(press1(SDL_SCANCODE_ESCAPE).buttons==0); /* Escape opens Display Settings */
    assert(press1(SDL_SCANCODE_BACKSPACE).buttons==BTN_CIRCLE);
    assert(press1(SDL_SCANCODE_F).buttons==BTN_SQUARE);
    assert(press1(SDL_SCANCODE_H).buttons==BTN_TRIANGLE);
    assert(press1(SDL_SCANCODE_Q).buttons==BTN_L1 && press1(SDL_SCANCODE_O).buttons==BTN_R1);
    assert(press1(SDL_SCANCODE_UP).buttons==BTN_UP && press1(SDL_SCANCODE_RIGHT).buttons==BTN_RIGHT);
    assert(press1(SDL_SCANCODE_TAB).buttons==BTN_OPTIONS);
    assert(press1(SDL_SCANCODE_T).buttons==CLICK); /* play_click turns it into a touch */
    PadData d=press1(SDL_SCANCODE_E);
    assert(d.buttons==BTN_L2 && d.l2==255);
    /* Sticks: no button bits, full tilt, both sticks at once. */
    const SDL_Scancode slide[]={SDL_SCANCODE_W,SDL_SCANCODE_D,SDL_SCANCODE_J};
    d=press(slide,3);
    assert(d.buttons==0);
    assert(d.left_y==0 && d.left_x==255 && d.right_x==0 && d.right_y==128);
    /* Two buttons at once, one from each hand. */
    const SDL_Scancode taps[]={SDL_SCANCODE_F,SDL_SCANCODE_H};
    assert(press(taps,2).buttons==(BTN_SQUARE|BTN_TRIANGLE));
    assert(press(NULL,0).buttons==0);
}

/* stick_deadzone: centred inside it, the full range still reached outside. */
static void test_stick_deadzone(void) {
    uint8_t x, y;
    stick(3000,-2000,0,&x,&y); assert(x==axis(3000) && y==axis(-2000));
    stick(3000,-2000,15,&x,&y); assert(x==128 && y==128);
    stick(32767,0,15,&x,&y); assert(x==255 && y==128);
    stick(0,-32768,40,&x,&y); assert(x==128 && y==0);
    stick(8000,0,15,&x,&y); assert(x>128 && x<axis(8000));
}
static void test_pad_buttons(void) {
    assert(sources_of(&pad_map,CLICK)==1); /* Back/View clicks the touchpad */
    assert(sources_of(&pad_map,BTN_CROSS)==1 && sources_of(&key_map,BTN_CROSS)==3);
}

int main(void) {
    test_default_keyboard();
    test_pad_buttons();
    test_stick_deadzone();
    puts("pad tests passed");
    return 0;
}
