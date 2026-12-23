/* The problem recorder (settings.ini recorder, off by default; Settings > Extras): what the game did in the
 * last 30 seconds, frame by frame, written to <save>/log/recording-<time>.txt when F9 or the settings page
 * asks for it, for bugs that a log line or a video alone does not explain. It only ever reads the game's
 * memory, and what it writes is about the game alone. */
#include "runtime.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "gpu/deception_gpu.h"

enum { FRAMES=1900, CHARACTERS=8, TRAPS=48, SCREENS=20 };
struct character { uint32_t at; float x,y,z; uint16_t action; uint8_t player; int16_t held_by; uint32_t state; };
struct trap { uint32_t at, serial; int16_t id, state; float time,x,y,z; uint32_t flags; };
struct screen { uint32_t kind; int32_t open, waiting, ready, state; };
struct frame {
    double time; int32_t number, mode, room, paused, scene, scene_state; uint32_t buttons, camera;
    float eye[3], look[3], moving;
    uint8_t traps_ran, screens_ran, characters, traps, screens;
    struct character character[CHARACTERS];
    struct trap trap[TRAPS];
    struct screen screen[SCREENS];
};
static struct frame *ring;
static uint64_t count;
static atomic_int on;
static atomic_int asked;

/* The window's thread: F9. Whether there is a recorder to save. */
int runtime_recorder_save(void) {
    if (!atomic_load(&on)) return 0;
    atomic_store(&asked,1);
    return 1;
}
/* The game's thread, once a frame: follows the setting. */
static int recording(void) {
    const int wanted=deception_recorder();
    if (wanted==atomic_load(&on)) return wanted;
    if (wanted && !(ring=calloc(FRAMES,sizeof(*ring)))) return 0;
    if (!wanted) { free(ring); ring=NULL; }
    count=0;
    atomic_store(&asked,0);
    atomic_store(&on,wanted);
    puts(wanted ? "Recorder: on: F9 saves the last 30 seconds to the log folder" : "Recorder: off");
    return wanted;
}

static uint64_t u64(const unsigned char *at) { uint64_t v; memcpy(&v,at,8); return v; }
static int32_t i32(const unsigned char *at) { int32_t v; memcpy(&v,at,4); return v; }
static const unsigned char *to(const unsigned char *at) { return (const unsigned char *)(uintptr_t)u64(at); }
static float apart(const struct character *a, const struct character *b) {
    return sqrtf((a->x-b->x)*(a->x-b->x)+(a->y-b->y)*(a->y-b->y)+(a->z-b->z)*(a->z-b->z));
}
static const struct frame *back(uint64_t n) { return n<count && n<FRAMES ? &ring[(count-1-n)%FRAMES] : NULL; }
static const struct character *same(const struct frame *f, uint32_t at) {
    for (int i=0;f && i<f->characters;++i) if (f->character[i].at==at) return &f->character[i];
    return NULL;
}
/* On the frame `n` back, the character went somewhere else and on the next one was back: how far. */
static float to_and_fro(uint64_t n, const struct character *now) {
    const struct character *before=same(back(n+1),now->at), *earlier=same(back(n+2),now->at);
    if (!before || !earlier) return 0;
    const float away=apart(now,before);
    return away>4 && apart(before,earlier)>4 && apart(now,earlier)<away*0.35f ? away : 0;
}

static void write_recording(void) {
    char path[4096], stamp[32];
    const time_t now=time(NULL);
    const struct tm *local=localtime(&now);
    const char *folder=runtime_file_user_dir(), *release=getenv("DECEPTION_RELEASE");
    if (!local || !strftime(stamp,sizeof(stamp),"%Y%m%d-%H%M%S",local)) return;
    snprintf(path,sizeof(path),"%s/log/recording-%s.txt",folder ? folder : ".",stamp);
    FILE *f=fopen(path,"wb");
    if (!f) { printf("Recorder: could not write %s\n",path); return; }
    const uint64_t kept=count<FRAMES ? count : FRAMES;
    const double end=back(0)->time;
    fprintf(f,"# %s, game_fps=%d, %llu frames\n",release ? release : "development build",deception_game_fps(),(unsigned long long)kept);
    fputs("# F frame seconds-before-F9 | mode room paused scene:state buttons | traps/screens ran | camera eye look move\n"
          "# C character: x y z action state, held by | T trap: name state time x y z flags | S screen: kind open waiting ready state\n"
          "# C, T and S lines stand for what changed on that frame. !! is something the recorder finds odd.\n",f);
    const struct frame *last=NULL;
    for (uint64_t n=kept;n--;) {
        const struct frame *const s=back(n);
        fprintf(f,"F %d %.3f | %x %d %x %d:%d %x | %d%d | %x %.1f %.1f %.1f  %.1f %.1f %.1f  %.2f\n",s->number,s->time-end,
                s->mode,s->room,s->paused,s->scene,s->scene_state,s->buttons,s->traps_ran,s->screens_ran,s->camera,
                s->eye[0],s->eye[1],s->eye[2],s->look[0],s->look[1],s->look[2],s->moving);
        for (int i=0;i<s->characters;++i) {
            const struct character *const c=&s->character[i], *const was=same(last,c->at);
            if (!was || memcmp(c,was,sizeof(*c)))
                fprintf(f,"  C %s%x: %.1f %.1f %.1f  %x %x%s%s\n",c->player ? "player " : "",c->at,c->x,c->y,c->z,c->action,c->state,
                        c->held_by>=0 ? " held by " : "",c->held_by>=0 ? runtime_game_trap_name(c->held_by) : "");
            const float away=to_and_fro(n,c);
            if (away>0) fprintf(f,"  !! %x jumps to and fro, %.1f\n",c->at,away);
        }
        for (int i=0;i<s->traps;++i) {
            const struct trap *const t=&s->trap[i], *was=NULL;
            for (int k=0;last && k<last->traps;++k) if (last->trap[k].at==t->at && last->trap[k].serial==t->serial) was=&last->trap[k];
            if (!was || was->state!=t->state || was->flags!=t->flags || was->x!=t->x || was->y!=t->y || was->z!=t->z)
                fprintf(f,"  T %s %x: %d %.2f  %.1f %.1f %.1f  %x\n",runtime_game_trap_name(t->id),t->at,t->state,t->time,t->x,t->y,t->z,t->flags);
        }
        for (int i=0;i<s->screens;++i)
            if (!last || i>=last->screens || memcmp(&s->screen[i],&last->screen[i],sizeof(s->screen[i])))
                fprintf(f,"  S %d %x: %d %d %d %d\n",i,s->screen[i].kind,s->screen[i].open,s->screen[i].waiting,s->screen[i].ready,s->screen[i].state);
        last=s;
    }
    fclose(f);
    printf("Recorder: saved %s\n",path);
    char text[96];
    snprintf(text,sizeof(text),"The last %.0f seconds are saved: log/recording-%s.txt",end-back(kept-1)->time,stamp);
    deception_gpu_notice(text,5000);
}

/* Once a frame, on the game's thread, before the screens' turn. `traps` is the traps' manager if they had
 * theirs on this frame, else NULL: only then are the characters and traps there to be read. */
void runtime_recorder_frame(const unsigned char *image, const unsigned char *traps, const unsigned char *screens, int traps_ran, int screens_ran) {
    if (!recording()) return;
    struct frame *const s=&ring[count%FRAMES];
    memset(s,0,sizeof(*s));
    struct timespec t;
    timespec_get(&t,TIME_UTC);
    s->time=(double)t.tv_sec+(double)t.tv_nsec*1e-9;
    s->number=i32(image+0xab5168);
    s->mode=i32(image+0xba1b70);
    s->paused=i32(image+0xab512c)|i32(image+0xab5134)<<4|i32(image+0xab513c)<<8;
    s->buttons=(uint32_t)i32(image+0xbcae54);
    s->traps_ran=(uint8_t)traps_ran;
    s->screens_ran=(uint8_t)screens_ran;
    s->room=-1;
    s->scene=-1;
    const unsigned char *const cameras=to(image+0xb9fb08), *const camera=cameras ? to(cameras+0xc0) : NULL;
    if (camera && traps) {
        s->camera=(uint32_t)(uintptr_t)camera;
        memcpy(s->eye,camera+0x10,sizeof(s->eye));
        memcpy(s->look,camera+0x20,sizeof(s->look));
    }
    const unsigned char *const battle=to(image+0xbc8860), *const stage=to(image+0xbc88a0), *const people=to(image+0xbbde48);
    if (traps && battle) { s->scene=i32(battle+0x50); s->scene_state=i32(battle+0x64); }
    if (traps && stage) {
        const unsigned char *const room=to(stage+8+8ull*(uint32_t)i32(stage+0xa4));
        if (room) s->room=i32(room);
    }
    const unsigned char *at=traps && people ? to(people+0x28) : NULL;
    for (at=at ? to(at+0x28) : NULL; at && s->characters<CHARACTERS; at=to(at+0xa6c0)) {
        struct character *const c=&s->character[s->characters++];
        const unsigned char *const by=to(at+0x8e0);
        c->at=(uint32_t)(uintptr_t)at;
        memcpy(&c->x,at,12);
        memcpy(&c->action,at+0x934,2);
        c->player=at[0x2150]&1;
        c->state=(uint32_t)i32(at+0x6d0);
        c->held_by=by ? (int16_t)i32(by+0x198) : -1;
    }
    at=traps ? to(traps+8) : NULL;
    for (at=at ? to(at+0x20) : NULL; at && s->traps<TRAPS; at=to(at+0x50b0)) {
        struct trap *const p=&s->trap[s->traps++];
        p->at=(uint32_t)(uintptr_t)at;
        p->serial=(uint32_t)i32(at+0x144);
        p->id=(int16_t)i32(at+0x198);
        p->state=(int16_t)i32(at+0x1b0);
        memcpy(&p->time,at+0x1b4,4);
        memcpy(&p->x,at+0x20,12);
        p->flags=(uint32_t)i32(at+0x1b8);
    }
    const uint64_t open=u64(screens+0x78);
    const unsigned char *const list=to(screens+0x88);
    for (uint64_t i=0;list && i<open && s->screens<SCREENS;++i) {
        const unsigned char *const one=to(list+16*i+8);
        if (!one) continue;
        struct screen *const p=&s->screen[s->screens++];
        const unsigned char *const table=to(one);
        p->kind=(uint32_t)(u64(table+16)-(uint64_t)(uintptr_t)image); /* its update */
        p->open=i32(one+0x1c); p->ready=i32(one+0x28); p->waiting=i32(one+0x30); p->state=i32(one+0x34);
    }
    ++count;

    /* Said in the log at once, too: three times within a second is no accident. */
    static struct { uint32_t at; int times; double since, told; } odd[CHARACTERS];
    for (int i=0;i<s->characters;++i) {
        const struct character *const c=&s->character[i];
        const float away=to_and_fro(0,c);
        if (away<=0) continue;
        if (odd[i].at!=c->at || s->time-odd[i].since>1) { odd[i].at=c->at; odd[i].times=0; odd[i].since=s->time; }
        if (++odd[i].times==3 && s->time-odd[i].told>10) {
            odd[i].told=s->time;
            printf("Recorder: WARNING: frame %d, room %d: %s jumps to and fro (%.0f)%s%s\n",s->number,s->room,c->player ? "the player" : "an enemy",
                   away,c->held_by>=0 ? ", held by " : "",c->held_by>=0 ? runtime_game_trap_name(c->held_by) : "");
        }
    }
    if (atomic_exchange(&asked,0)) write_recording();
}
