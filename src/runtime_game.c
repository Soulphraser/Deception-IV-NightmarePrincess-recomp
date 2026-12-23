/* The game's version, logged first so a bug report's log tells which dump it came from: param.sfo's
 * TITLE_ID and APP_VER, and the eboot's SHA-256 that scripts/prepare.py records in analysis.json
 * beside the image. */
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#include "gpu/deception_gpu.h"

/* eboot.bin builds the runner has been run with. */
static const struct { const char *sha256, *version; } known_builds[]={
    {"672a112880e0b49a795dbcace1881c05067bb893cfb94b02a15a6ff139d3da21","1.01"},
};

/* "source_sha256" from analysis.json in the folder of `image_path`. */
static int eboot_sha256(const char *image_path, char *out) {
    char path[4096];
    const char *slash=strrchr(image_path,'/'), *back=strrchr(image_path,'\\');
    if (back>slash) slash=back;
    const int dir=slash ? (int)(slash-image_path)+1 : 0;
    snprintf(path,sizeof(path),"%.*sanalysis.json",dir,image_path);
    FILE *f=fopen(path,"rb");
    if (!f) return 0;
    char head[4096];
    const size_t n=fread(head,1,sizeof(head)-1,f);
    fclose(f);
    head[n]=0;
    const char *sha=strstr(head,"\"source_sha256\": \"");
    if (!sha || strspn(sha+18,"0123456789abcdef")<64) return 0;
    memcpy(out,sha+18,64); out[64]=0;
    return 1;
}

void runtime_game_identify(const char *title_id, const char *app_version, const char *app0, const char *image_path) {
    (void)app0;
    char sha[65]="";
    const char *build=NULL;
    if (eboot_sha256(image_path,sha))
        for (size_t i=0;i<sizeof(known_builds)/sizeof(*known_builds);++i)
            if (!strcmp(sha,known_builds[i].sha256)) build=known_builds[i].version;
    printf("Game: %s version %s, eboot.bin sha256 %s (%s%s)\n",title_id[0] ? title_id : "?",
           app_version[0] ? app_version : "unknown",sha[0] ? sha : "unknown",
           build ? "known build " : "a build the runner was not checked with",build ? build : "");
}


/* DECEPTION_TRACE_CALLS=<offset>[,<offset>...] (hex guest offsets of `call rel32` instructions):
 * each call goes through a stub that logs the callee's return value (rax). A development aid for
 * finding which step of a sequence fails. */
static ABI void trace_return(uint64_t site, uint64_t value) {
    printf("Trace: call at 0x%llx returned 0x%llx\n",(unsigned long long)site,(unsigned long long)value);
    fflush(stdout);
}
/* Writes `n` bytes into the loaded (read-only, executable) image. */
static void write_code(unsigned char *at, const void *bytes, size_t n) {
#ifdef _WIN32
    DWORD old;
    VirtualProtect(at,n,PAGE_EXECUTE_READWRITE,&old);
    memcpy(at,bytes,n);
    VirtualProtect(at,n,old,&old);
#else
    unsigned char *page=(unsigned char *)((uintptr_t)at&~(uintptr_t)4095);
    mprotect(page,(size_t)(at+n-page+4095)&~(size_t)4095,PROT_READ|PROT_WRITE|PROT_EXEC);
    memcpy(at,bytes,n);
    mprotect(page,(size_t)(at+n-page+4095)&~(size_t)4095,PROT_READ|PROT_EXEC);
#endif
}

/* DECEPTION_POKE=<offset>=<hex bytes>[,...]: writes bytes into the image (development). */
static void poke(unsigned char *image) {
    const char *list=getenv("DECEPTION_POKE");
    for (const char *s=list; s && *s;) {
        char *end;
        const uint64_t at=strtoull(s,&end,16);
        if (end==s || *end!='=') break;
        s=end+1;
        unsigned char bytes[64]; size_t n=0;
        while (n<sizeof(bytes) && isxdigit((unsigned char)s[0]) && isxdigit((unsigned char)s[1])) {
            char two[3]={s[0],s[1],0}; bytes[n++]=(unsigned char)strtoul(two,NULL,16); s+=2;
        }
        if (*s==',') ++s;
        write_code(image+at,bytes,n);
        printf("Poke: %zu bytes at 0x%llx\n",n,(unsigned long long)at);
    }
}

/* The title menu's UPLOAD DATA and DOWNLOAD DATA copy the save to and from PSN, which is not there.
 * They become SETTINGS and EXIT GAME: the menu's state for each (12 and 13 of the switch at
 * 0xb43ff, which ask "This will overwrite..." first) calls the runner instead, then goes on where
 * the game does after a "no" (0xb4972: the menu takes input again, state 2). Their labels are
 * redrawn to match (gpu/shim/deception_icons.cpp). Another eboot build keeps the game's entries. */
static ABI void title_settings(void) {
    puts("Title menu: SETTINGS");
    deception_display_settings_open();
}
static ABI void title_exit(void) {
    puts("Title menu: EXIT GAME");
    deception_exit_prompt_open();
}
static void title_entries(unsigned char *image) {
    enum { RESUME=0xb4972, SIZE=17 };
    static const struct { uint32_t at; unsigned char original[SIZE]; ABI void (*chosen)(void); } entries[]={
        {0xb461b,{0x44,0x8b,0x73,0x18,0xe8,0x1c,0xc5,0x0a,0x00,0x41,0x83,0xfe,0x00,0x0f,0x84,0xaa,0x02},title_settings},
        {0xb46b3,{0x83,0x7b,0x18,0x00,0x74,0x1a,0xe8,0x82,0xc4,0x0a,0x00,0x85,0xc0,0x0f,0x84,0x5d,0x02},title_exit},
    };
    static const unsigned char resume[]={0x48,0x8b,0x7b,0x20,0x48,0x85,0xff,0x74,0x07,0x31,0xf6,0xe8};
    int known=!memcmp(image+RESUME,resume,sizeof(resume));
    for (int i=0;i<2;++i) known=known && !memcmp(image+entries[i].at,entries[i].original,SIZE);
    if (!known) { puts("Title menu: not the code this runner knows; UPLOAD DATA and DOWNLOAD DATA stay"); return; }
    for (int i=0;i<2;++i) {
        const uint64_t chosen=(uint64_t)(uintptr_t)entries[i].chosen;
        const int32_t rel=(int32_t)(RESUME-(entries[i].at+SIZE));
        unsigned char code[SIZE]={0x48,0xb8,[10]=0xff,[11]=0xd0,[12]=0xe9}; /* mov rax,chosen; call rax; jmp */
        memcpy(code+2,&chosen,8);
        memcpy(code+13,&rel,4);
        write_code(image+entries[i].at,code,SIZE);
    }
    deception_gpu_title_labels();
}

/* settings.ini skip_intro: the game starts at its title screen ("Press ANY button"). Its screens are
 * numbered modes: the boot mode (0) asks for 7, the KOEI TECMO and TECMO logos and the autosave
 * notice, which then asks for 5, the check of the save data, and that leads to 8, the title. Here
 * the boot mode asks for 5 itself (the number in its mov dword [rdi+0x14],7). */
static void skip_intro(unsigned char *image) {
    enum { REQUEST=0xa47cd };
    static const unsigned char original[]={0xc7,0x47,0x14,0x07,0x00,0x00,0x00,0xc7,0x47,0x08,0x00,0x00,0x00,0x00};
    if (!deception_skip_intro()) return;
    if (memcmp(image+REQUEST,original,sizeof(original))) { puts("Intro: not the code this runner knows; it plays"); return; }
    write_code(image+REQUEST+3,"\x05",1);
    puts("Intro: skipped (settings.ini skip_intro=1)");
}

/* NEW GAME asks "Carry over Deception IV: Blood Ties save data?" on a screen of its own (mode 0x3a),
 * which would fetch the PS3 or PS Vita game's data from PSN. That is not there, so the question isn't
 * asked: its state (3 of the table at 0xb53f70; the state is +4 of its object) goes at once to the
 * one a "no" leads to (10), which starts the new game. */
static void skip_carry_over(unsigned char *image) {
    enum { ASK=0x645e0 };
    static const unsigned char original[]={0x55,0x48,0x89,0xe5,0x53,0x50,0x48,0x89,0xfb,0xe8,0x52,0xc5,0x0f,0x00,0x85,0xc0};
    static const unsigned char answer_no[]={0xc7,0x47,0x04,0x0a,0x00,0x00,0x00,0xc3}; /* mov dword [rdi+4],10; ret */
    if (memcmp(image+ASK,original,sizeof(original))) { puts("New game: not the code this runner knows; it asks for Blood Ties data"); return; }
    write_code(image+ASK,answer_no,sizeof(answer_no));
}

/* 0x27c720 marks each model (a character is several: body, head, weapon) as left out of the picture (4) and of
 * the shadows (0x40, which 0x288be0 goes by). It left out the shadow of what the camera does not see, so with a
 * low light the shadow of someone behind or beside the camera vanished from the floor in front of it, or lost
 * its head. Without that jump only what is too far away is left out here, and the light's own test (0x433cf0)
 * still leaves out what cannot reach the picture. DECEPTION_CUT_SHADOWS=1 keeps the game's way. */
static void whole_shadows(unsigned char *image) {
    enum { VIEW_TEST=0x27d164 };
    static const unsigned char original[]={0x85,0xc0,0x75,0x28}; /* test eax,eax; jne: out of view */
    if (getenv("DECEPTION_CUT_SHADOWS")) return;
    if (memcmp(image+VIEW_TEST,original,sizeof(original))) { puts("Shadows: not the code this runner knows; they go with who casts them"); return; }
    write_code(image+VIEW_TEST+2,"\x90\x90",2);
}

/* ---- The game's pace: what keeps to 30 steps a second when the game runs at 60, and the log lines
 * that show it. The hooks are in place at 30 too, where they only count, so that a log of each can be
 * laid side by side. */
static unsigned char *game_image;
static int game_sixty;
static unsigned pace_off; /* DECEPTION_PACE_OFF: bits of the steps below (1 the enemies' decisions, 2 traps, 4 movies, 8 screens) that are to run at every frame (development) */
static int32_t game_frame(void) { int32_t n; memcpy(&n,game_image+0xab5168,4); return n; } /* frames run so far */
static double seconds_now(void) {
    struct timespec t;
    timespec_get(&t,TIME_UTC);
    return (double)t.tv_sec+(double)t.tv_nsec*1e-9;
}
static const char *log_time(void) {
    static char text[16];
    const time_t now=time(NULL);
    const struct tm *local=localtime(&now);
    if (!local || !strftime(text,sizeof(text),"[%H:%M:%S]",local)) text[0]=0;
    return text;
}

static unsigned char *traps_now; /* the traps' manager and the frame of its last turn, for the recorder */
static int32_t traps_now_frame;
static int traps_off; /* this frame is one they are left out of */

/* Of the steps something takes once a frame, true for those to leave out: at 60 every second one. */
static int off_frame(const void *thing) {
    enum { SETS=512, WAYS=4 };
    static struct { const void *thing; int32_t frame; } taken[SETS][WAYS]; /* by address; the frame of its last step */
    if (!game_sixty) return 0;
    const int32_t frame=game_frame();
    const uintptr_t at=(uintptr_t)thing;
    const size_t set=(at^at>>4^at>>13)%SETS;
    int way=0;
    for (int i=0;i<WAYS;++i) {
        if (taken[set][i].thing==thing) { way=i; break; }
        if (taken[set][i].frame<taken[set][way].frame) way=i;
    }
    if (taken[set][way].thing==thing && frame-taken[set][way].frame==1) return 1;
    taken[set][way].thing=thing;
    taken[set][way].frame=frame;
    return 0;
}

static struct pace {
    double since; int32_t since_frame;
    unsigned trap_calls, trap_steps, movie_calls, movie_steps, screen_calls, screen_steps, script_calls, script_steps, steps;
    double step_gaps; unsigned gaps;
} pace;

/* The menus and the HUD are Scaleform (Flash) movies of 30 frames a second. Each screen's code advances its
 * movies once a frame (0x223c50) and takes one as finished when that left its frame number as it was
 * (0x224160). At 60 an advance of half a frame does so every other time: animations were cut short, and
 * the HP bar's shake started over for ever. So a movie advances a whole frame every second time, and what
 * the last advance found stands in between. A movie just sent to another frame (`before` -1) advances at
 * once, as at 30. */
/* 0x36dc60, once a frame: each screen's update, which counts frames of its own too (how long a line of the
 * combo display stays, how fast a long text scrolls). So all of a screen's update runs every second frame, with
 * the 1/30 s the game gives it. The marks on characters (0x191e60) count nothing and are to follow the
 * camera: they run at every frame. A button pressed on a frame left out (the pad's edges, 0xbcae58 on: pressed,
 * pressed or repeated, let go) counts for the next. */
static ABI void (*screens_original)(void *);
static ABI void screens_step(unsigned char *screens) {
    enum { EDGES=0xbcae58, MARKS=0x191e60, UPDATE=0x36d2b0 };
    static uint32_t missed[3];
    static const char one;
    const int off=!(pace_off&8) && off_frame(&one);
    runtime_recorder_frame(game_image,game_frame()-traps_now_frame<=1 ? traps_now : NULL,screens,!traps_off,!off);
    if (!game_sixty || pace_off&8) { screens_original(screens); return; }
    ++pace.screen_calls;
    pace.screen_steps+=!off;
    uint32_t now[3], both[3];
    memcpy(now,game_image+EDGES,sizeof(now));
    for (int i=0;i<3;++i) { both[i]=now[i]|missed[i]; missed[i]=off ? now[i] : 0; }
    if (!off) memcpy(game_image+EDGES,both,sizeof(both));
    /* The list may grow as a screen opens another. */
    for (uint64_t i=0;;++i) {
        uint64_t count; unsigned char *entries, *screen;
        memcpy(&count,screens+0x78,8);
        memcpy(&entries,screens+0x88,8);
        if (i>=count) break;
        memcpy(&screen,entries+16*i+8,8);
        if (!screen) continue;
        void *const *table;
        int32_t ready, waiting, open, begun;
        memcpy(&table,screen,8);
        memcpy(&begun,screen+0x18,4); memcpy(&open,screen+0x1c,4);
        memcpy(&ready,screen+0x28,4); memcpy(&waiting,screen+0x30,4);
        const int marks=table[2]==(void *)(game_image+MARKS);
        if (off && !marks) continue;
        if (marks || !open || (!ready && !waiting)) { ((ABI void (*)(void *))(uintptr_t)(game_image+UPDATE))(screen); continue; }
        if (!begun) { /* as 0x36d2b0 does, but for the time */
            begun=1;
            ((ABI void (*)(void *))(uintptr_t)table[9])(screen);
            memcpy(screen+0x18,&begun,4);
        }
        ((ABI void (*)(void *,float))(uintptr_t)table[2])(screen,1/30.0f);
    }
    if (!off) memcpy(game_image+EDGES,now,sizeof(now));
}

struct ui_movie { void *movie; int32_t playing, unused, before, after; };
static ABI void ui_advance(struct ui_movie *m, float seconds) {
    if (!m->movie) return;
    ++pace.movie_calls;
    if (seconds<0.02f && !(pace_off&4)) {
        if (off_frame(m) && m->before!=-1) return;
        seconds*=2;
    }
    ++pace.movie_steps;
    ABI int32_t (*const frame_of)(void *)=(ABI int32_t (*)(void *))(uintptr_t)(game_image+0x5166d0);
    m->before=frame_of(m->movie);
    if (m->playing) {
        void *const *const table=*(void *const **)m->movie;
        ((ABI void (*)(void *,float))(uintptr_t)table[6])(m->movie,seconds);
    }
    m->after=frame_of(m->movie);
}

/* 0x15a1b0, a list of choices such as START, SELECT PLAYER, ... of a quest: up to 8 lines, each with a movie that
 * wipes it in (state 1) and one for when it stands (2). The game waits for the first line alone and then gives
 * all their standing movie. The chosen line's bar takes four frames and the others are done after one, so these
 * stood cut at two thirds of their width until the bar was done, and one frame more; with the choice on another
 * line the bar was cut short instead. Here each line goes on in the frame its own movie ends. */
static ABI void (*list_original)(void *, float);
static ABI void list_step(unsigned char *list, float seconds) {
    enum { STATE=0x34, LINES=0x78, LINE=0x550, COUNT=0x2af8, CHOSEN=0x2afc, STAND=0x15b0b0, ADVANCE=0x223c50, LONGEST=30 };
    static struct { const void *list; unsigned done; int frames; } wipes[4], *w;
    static unsigned next;
    int32_t state;
    uint32_t count, chosen;
    memcpy(&state,list+STATE,4); memcpy(&count,list+COUNT,4); memcpy(&chosen,list+CHOSEN,4);
    w=NULL;
    for (int i=0;i<4;++i) if (wipes[i].list==list) w=&wipes[i];
    if (state!=1 || count>8) { if (w) w->list=NULL; list_original(list,seconds); return; }
    if (!w) { w=&wipes[next++%4]; w->list=list; w->done=0; w->frames=0; }
    const int32_t standing=2;
    memcpy(list+STATE,&standing,4); /* the original then only advances the lines */
    list_original(list,seconds);
    const int late=++w->frames>=LONGEST; /* never kept from the player */
    for (uint32_t i=0;i<count;++i) {
        unsigned char *const line=list+LINES+LINE*i;
        struct ui_movie *movie;
        memcpy(&movie,line,8);
        if (w->done>>i&1 || (movie && movie->movie && movie->before!=movie->after && !late)) continue;
        w->done|=1u<<i;
        ((ABI void (*)(void *, int))(uintptr_t)(game_image+STAND))(line,i==chosen);
        if (movie) ((ABI void (*)(void *, float))(uintptr_t)(game_image+ADVANCE))(movie,seconds);
    }
    if (w->done==(1u<<count)-1) w->list=NULL;
    else memcpy(list+STATE,&state,4);
}

/* 0x2936f0, the game's last pass over the scene (tone, colours, bloom): its values are in the block *0xbc0980.
 * At +0x30 are those of a small FXAA of its own: contrast needed, least contrast needed, sharpness, reach. It
 * blends along an edge for 2 pixels at most, which leaves the steps of long edges and spoils the pattern
 * FXAA and SMAA (settings anti_aliasing) go by. So while one of these is on nothing has the contrast
 * for the game's. DECEPTION_GAME_FXAA=1 leaves it on, to compare. */
static ABI void (*finish_original)(void *, void *, void *, void *, uint64_t);
static ABI void finish_step(void *pass, void *b, void *c, void *d, uint64_t e) {
    static int keep=-1;
    if (keep<0) { const char *env=getenv("DECEPTION_GAME_FXAA"); keep=env && env[0]=='1'; }
    unsigned char *values;
    memcpy(&values,game_image+0xbc0980,8);
    if (!values || keep || !deception_anti_aliasing()) { finish_original(pass,b,c,d,e); return; }
    const float never=1e9f;
    float least;
    memcpy(&least,values+0x34,4);
    memcpy(values+0x34,&never,4);
    finish_original(pass,b,c,d,e);
    memcpy(values+0x34,&least,4);
}

/* Characters' actions, traps, the stages' doors and machines, and the story scenes are scripts that run on
 * until their next frame, and count time in frames. */
static ABI int (*script_original)(void *, float);
static ABI int (*story_original)(void *);
static ABI void (*portrait_original)(void *);
static ABI void (*traps_original)(void *);
static ABI void (*traps_late_original)(void *);
static ABI void (*ai_original)(float);
static ABI void (*footstep_original)(void *, void *);

/* 0x3770, a character's: adds up `frames` (1, less in slow motion) and runs the script for each whole one,
 * for each two at 60 (see the edits below); and in any case on an action's first frame, which then is to
 * count as one. */
static ABI int script_step(void *script, float frames) {
    int32_t ran; float *const sum=(float *)((char *)script+0x10);
    memcpy(&ran,(char *)script+0xc,4);
    if (game_sixty && !ran && frames>=1 && *sum<1) *sum=1;
    if (frames>=1) { ++pace.script_calls; if (*sum+frames>=(game_sixty ? 2 : 1)) ++pace.script_steps; }
    return script_original(script,frames);
}
/* 0x150660, a story scene's; it returns whether there is more to come. */
static ABI int story_step(void *script) {
    int32_t ended;
    memcpy(&ended,(char *)script+4,4);
    return !ended && off_frame(script) ? 1 : story_original(script);
}
/* 0x1d41f0, the fades and moves of a story scene's portrait, in frames. */
static ABI void portrait_step(void *portrait) { if (!off_frame(portrait)) portrait_original(portrait); }

/* 0x2c22f0, the enemies' decisions: whole frames, none in slow motion. */
static ABI void ai_step(float frames) {
    static const char ai;
    ai_original(!(pace_off&1) && frames>=1 && off_frame(&ai) ? 0 : frames);
}

/* 0x305e0, what is in effect on the player for a number of frames. */
static ABI void (*effects_original)(void *);
static ABI void effects_step(void *effects) { if (!off_frame(effects)) effects_original(effects); }

/* 0xd1a80, the captions at a scene's start: their frame (+0x60) goes up by one at each call. */
static ABI void (*caption_original)(unsigned char *, void *);
static ABI void caption_step(unsigned char *caption, void *with) {
    int32_t frame;
    memcpy(&frame,caption+0x60,4);
    if (frame>0 && off_frame(caption)) { --frame; memcpy(caption+0x60,&frame,4); }
    caption_original(caption,with);
}

/* "Gimmick_Single_Door" for a trap's number: that gives its script's (0x7332a0), that a file's (0x731280,
 * without the numbers 200 to 258), and that the file's path (0xb76bd0). */
static const char *script_name(int32_t id) {
    static char name[48];
    snprintf(name,sizeof(name),"trap %d",id);
    int32_t kind[7]={0}, script=-1;
    for (int i=0;i<363;++i) {
        memcpy(kind,game_image+0x7332a0+sizeof(kind)*(size_t)i,sizeof(kind));
        if (kind[0]==id) { script=kind[3]; break; }
    }
    if (script<0 || script>=500) return name;
    uint32_t file, of;
    memcpy(&file,game_image+0x731280+4*(size_t)(script>199 ? script-59 : script),4);
    for (size_t i=0;i<242;++i) {
        const char *path;
        memcpy(&of,game_image+0xb76bd0+16*i+8,4);
        if (of!=file) continue;
        memcpy(&path,game_image+0xb76bd0+16*i,8);
        const char *const last=path ? strrchr(path,'/') : NULL;
        if (!last) return name;
        snprintf(name,sizeof(name),"%s",last+1);
        char *const end=strstr(name,"_scr.bin");
        if (end) *end=0;
        return name;
    }
    return name;
}

const char *runtime_game_trap_name(int32_t id) { return script_name(id); }

/* The log's lines on a battle: the room the player is in, each trap, door and machine as it goes from one
 * state to the next and how long that took, and once a minute how fast everything ran. */
static void log_battle(const unsigned char *traps) {
    static struct { const void *actor; uint32_t serial; int32_t id, state; double since; } known[256];
    static int32_t room=-2;
    static double lines_since; static unsigned lines;
    const double now=seconds_now();
    const unsigned char *stage, *current;
    int32_t in=-1;
    memcpy(&stage,game_image+0xbc88a0,8);
    if (stage) {
        uint32_t index;
        memcpy(&index,stage+0xa4,4);
        memcpy(&current,stage+index*8ull+8,8);
        if (current) memcpy(&in,current,4);
    }
    if (in!=room) printf("%s Room: %d\n",log_time(),room=in);

    if (now-lines_since>60) { lines_since=now; lines=0; }
    const unsigned char *list, *actor=NULL;
    memcpy(&list,traps+8,8);
    if (list) memcpy(&actor,list+0x20,8);
    for (int n=0; actor && n<512; ++n, memcpy(&actor,actor+0x50b0,8)) {
        uint32_t serial; int32_t id, state;
        memcpy(&id,actor+0x198,4);
        memcpy(&serial,actor+0x144,4);
        memcpy(&state,actor+0x1b0,4);
        size_t slot=0; /* the game takes them from a pool, so the same addresses come back */
        while (slot<sizeof(known)/sizeof(*known) && known[slot].actor && known[slot].actor!=actor) ++slot;
        if (slot==sizeof(known)/sizeof(*known)) continue;
        if (known[slot].actor==actor && known[slot].serial==serial && known[slot].id==id) {
            if (known[slot].state==state) continue;
            if (++lines<=150) printf("%s Trap: %s: state %d for %.2f s, now %d\n",log_time(),script_name(id),known[slot].state,now-known[slot].since,state);
        }
        known[slot].actor=actor; known[slot].id=id; known[slot].serial=serial; known[slot].state=state; known[slot].since=now;
    }

    const int32_t frame=game_frame();
    const double passed=now-pace.since;
    if (passed>=60) {
        if (passed<90) {
            const double fps=(frame-pace.since_frame)/passed;
            const double traps_a_second=pace.trap_calls ? fps*pace.trap_steps/pace.trap_calls : 0;
            const double screens=pace.screen_calls ? fps*pace.screen_steps/pace.screen_calls : fps; /* with its movies' share of it: */
            const double movies=pace.movie_calls ? screens*pace.movie_steps/pace.movie_calls : 0;
            const double scripts=pace.script_calls ? fps*pace.script_steps/pace.script_calls : 0;
            printf("%s Speed: %.1f FPS; steps a second: traps and doors %.1f, characters %.1f, menus and HUD %.1f (30 is right); "
                   "%u footsteps, one every %.2f s\n",log_time(),fps,traps_a_second,scripts,movies,pace.steps,pace.gaps ? pace.step_gaps/pace.gaps : 0);
            if (fps>29 && (traps_a_second>33 || scripts>33 || movies>33)) printf("%s Speed: WARNING: something above runs too fast\n",log_time());
        }
        memset(&pace,0,sizeof(pace));
        pace.since=now;
        pace.since_frame=frame;
    }
}

/* 0x110190, the traps and all that works like them (their hits, scripts and movements), and 0x110210, their
 * second pass in the same frame. On a frame left out they hold still but have to be drawn, which is what they
 * do in the pause menu; two bits of a trap's flags (+0x1b8) ask for that: 2, as if paused, and 0x40, also
 * while a special scene stops the rest. One that is paused anyway (the pause menu, or the close-up of a
 * trap that has caught someone) is left alone: the first bit also has it pull whom it holds into place, which
 * a paused one does not, and they would jump to and fro. The buttons pressed on a frame left out count for the next. */
static void hold_traps(unsigned char *manager, void (*pass)(unsigned char *manager)) {
    static struct { unsigned char *trap; uint32_t serial, flags; } held[512];
    unsigned char *list, *trap=NULL;
    int n=0;
    memcpy(&list,manager+8,8);
    if (!list) return;
    void *battle;
    memcpy(&battle,game_image+0xbc8860,8);
    const int paused=((ABI int (*)(int))(uintptr_t)(game_image+0x1f9b0))(0) &&
                     !((ABI int (*)(void *))(uintptr_t)(game_image+0x2b8520))(battle);
    for (memcpy(&trap,list+0x20,8); trap && n<512; memcpy(&trap,trap+0x50b0,8)) {
        held[n].trap=trap;
        memcpy(&held[n].serial,trap+0x144,4);
        memcpy(&held[n].flags,trap+0x1b8,4);
        int32_t part_of; /* another trap's, as an arrow */
        memcpy(&part_of,trap+0x19c,4);
        const uint32_t flags=held[n].flags|(paused && !part_of && !(held[n].flags&0x21) ? 0 : 0x42);
        ++n;
        memcpy(trap+0x1b8,&flags,4);
    }
    pass(manager);
    while (n--) { /* one that has gone in between may already be another */
        uint32_t serial;
        memcpy(&serial,held[n].trap+0x144,4);
        if (serial==held[n].serial) memcpy(held[n].trap+0x1b8,&held[n].flags,4);
    }
}
static void draw_traps(unsigned char *manager) {
    void *list;
    memcpy(&list,manager+8,8);
    ((ABI void (*)(void *))(uintptr_t)(game_image+0x120130))(list);
}
static void draw_traps_late(unsigned char *manager) { traps_late_original(manager); }
static ABI void traps_step(void *traps) {
    static const char one; static uint32_t missed;
    uint32_t pressed;
    unsigned char *const buttons=game_image+0xbcae58;
    traps_off=!(pace_off&2) && off_frame(&one);
    traps_now=traps;
    traps_now_frame=game_frame();
    ++pace.trap_calls;
    memcpy(&pressed,buttons,4);
    if (traps_off) { missed=pressed; hold_traps(traps,draw_traps); return; }
    ++pace.trap_steps;
    const uint32_t both=pressed|missed;
    missed=0;
    memcpy(buttons,&both,4);
    traps_original(traps);
    memcpy(buttons,&pressed,4);
    log_battle(traps);
}
static ABI void traps_late_step(void *traps) {
    if (traps_off) hold_traps(traps,draw_traps_late); else traps_late_original(traps);
}

/* 0x11d090(trap, character): whether the trap holds the character. One just hit asks on its next frame, and
 * breaks free of a trap that says no: at 60 the trap may not have had its turn yet, which would have it take
 * hold. Until then the one that hit it (+0x8b8, while +0x6d0 has 0x8000) does. */
static ABI int (*holds_original)(void *, const unsigned char *);
static ABI int trap_holds(void *trap, const unsigned char *character) {
    if (holds_original(trap,character)) return 1;
    const void *by; uint32_t state;
    memcpy(&by,character+0x8b8,8);
    memcpy(&state,character+0x6d0,4);
    return traps_off && by==trap && state&0x8000;
}

/* 0xd9bf0, a footstep's sound: the time between the steps of one character, for the log. */
static ABI void footstep(void *sounds, void *character) {
    static struct { const void *character; double at; } last[64];
    const size_t slot=((uintptr_t)character>>8)%64;
    const double now=seconds_now(), gap=now-last[slot].at;
    ++pace.steps;
    if (last[slot].character==character && gap<1) { pace.step_gaps+=gap; ++pace.gaps; }
    last[slot].character=character;
    last[slot].at=now;
    footstep_original(sounds,character);
}

/* Sends the function at `at` to `to`; what comes back calls the original, whose first `size` bytes (whole
 * instructions, none relative to rip) have moved. */
static void *hook(unsigned char **stubs, unsigned char *at, size_t size, uintptr_t to) {
    static const unsigned char absolute[6]={0xff,0x25}; /* jmp [rip+0] */
    unsigned char *const enter=*stubs, *const original=enter+14;
    const uint64_t target=to, back=(uint64_t)(uintptr_t)(at+size);
    memcpy(enter,absolute,6); memcpy(enter+6,&target,8);
    memcpy(original,at,size);
    memcpy(original+size,absolute,6); memcpy(original+size+6,&back,8);
    *stubs=original+size+14;
    unsigned char jump[5]={0xe9};
    const int32_t rel=(int32_t)(enter-(at+5));
    memcpy(jump+1,&rel,4);
    write_code(at,jump,sizeof(jump));
    return original;
}
/* False, with nothing changed, for another eboot build. */
static int pace_hooks(unsigned char *image) {
    static const struct { uint32_t at; unsigned char size, code[16]; } known[]={
        {0x3770,8,{0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56}},
        {0x110190,9,{0x55,0x48,0x89,0xe5,0x53,0x50,0x48,0x89,0xfb}},
        {0x110210,7,{0x48,0x8b,0x7f,0x08,0x48,0x85,0xff}},
        {0x2c22f0,6,{0x55,0x48,0x89,0xe5,0x53,0x50}},
        {0x150660,6,{0x55,0x48,0x89,0xe5,0x41,0x56}},
        {0x1d41f0,6,{0x55,0x41,0x57,0x41,0x56,0x53}},
        {0xd9bf0,8,{0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56}},
        {0x11d090,7,{0x48,0x81,0xc7,0x78,0x4d,0x00,0x00}},
        {0x36dc60,8,{0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56}},
        {0x305e0,8,{0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56}},
        {0xd1a80,8,{0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56}},
        {0x223c50,15,{0x55,0x48,0x89,0xe5,0x53,0x50,0x48,0x89,0xfb,0x48,0x8b,0x3b,0x48,0x85,0xff}},
        {0x15a1b0,8,{0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56}},
        {0x2936f0,8,{0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56}},
    };
    for (size_t i=0;i<sizeof(known)/sizeof(*known);++i) if (memcmp(image+known[i].at,known[i].code,known[i].size)) return 0;
    unsigned char *stubs=runtime_image_map(4096,PROT_READ|PROT_WRITE|PROT_EXEC);
    const int64_t reach=(int64_t)(stubs-image);
    if (!stubs || reach!=(int32_t)reach) return 0;
#define HOOK(i,original,to) original=(__typeof__(original))(uintptr_t)hook(&stubs,image+known[i].at,known[i].size,(uintptr_t)(to))
    HOOK(0,script_original,script_step);
    HOOK(1,traps_original,traps_step);
    HOOK(2,traps_late_original,traps_late_step);
    HOOK(3,ai_original,ai_step);
    HOOK(4,story_original,story_step);
    HOOK(5,portrait_original,portrait_step);
    HOOK(6,footstep_original,footstep);
    HOOK(7,holds_original,trap_holds);
    HOOK(8,screens_original,screens_step);
    HOOK(9,effects_original,effects_step);
    HOOK(10,caption_original,caption_step);
    HOOK(12,list_original,list_step);
    HOOK(13,finish_original,finish_step);
#undef HOOK
    hook(&stubs,image+known[11].at,known[11].size,(uintptr_t)ui_advance);
    return 1;
}

/* settings.ini game_fps=60 (experimental): the engine's own 60 FPS mode, which the game leaves off. Its
 * time object (0xab5108) has a mode at +0x58, 2 for 30 FPS and 1 for 60, that sets the flip rate and
 * that frame counts, key repeats and per-frame speeds follow, and a step in seconds at +0x10 that the
 * battles, characters and events follow. The game sets the mode to 2 as it starts and the step to 1/30
 * at each frame, so both change here. The flip rate is only set when it differs from +0x5c, which starts
 * out saying 60 though the video out was opened for 30, so it is set at every frame. The step is also handed on as frames: to the screens in frames
 * of the current rate, to the sound in 30ths of a second, so the sound's three calls keep the 30. One
 * screen (mode 0x20) turns its frames into seconds with a 1/30 of its own. */
static void sixty_fps(unsigned char *image) {
    const int hooked=pace_hooks(image);
    if (getenv("DECEPTION_PACE_OFF")) pace_off=(unsigned)strtoul(getenv("DECEPTION_PACE_OFF"),NULL,0);
    static const struct { uint32_t at; unsigned char size, original[16], changed[16]; } edits[]={
        {0x1e02e,7,{0xc7,0x43,0x58,0x02,0x00,0x00,0x00},{0xc7,0x43,0x58,0x01,0x00,0x00,0x00}},   /* the mode */
        {0x1f586,5,{0x83,0xf8,0x01,0x74,0x1b},{0x83,0xf8,0x01,0x90,0x90}},                       /* the flip rate */
        {0x1e880,10,{0x48,0xb8,0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d},                          /* the step */
                    {0x48,0xb8,0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c}},
        {0x1ea4b,8,{0xc5,0xfa,0x10,0x05,0xe9,0x26,0x85,0x00},{0xc5,0xfa,0x10,0x05,0xe5,0x26,0x85,0x00}}, /* 60 to the 30 beside it */
        {0x871148,4,{0x00,0x00,0x70,0x42},{0x00,0x00,0xf0,0x41}},                                 /* 60 to 30 */
        {0x871168,4,{0x00,0x00,0x70,0x42},{0x00,0x00,0xf0,0x41}},
        {0x872a70,4,{0x89,0x88,0x08,0x3d},{0x89,0x88,0x88,0x3c}},                                 /* 1/30 to 1/60 */
        {0x86ed2c,8,{0x00,0x00,0x80,0x3f,0x00,0x00,0x80,0xbf},{0x00,0x00,0x00,0x40,0x00,0x00,0x00,0xc0}}, /* a character's script runs every second frame */
        {0x89c710,8,{0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d},{0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c}},   /* the menus' and HUD's animations: a fixed 1/30 s a frame */
        {0xbeff4,3,{0x83,0xf8,0x1e},{0x83,0xf8,0x3c}},                                              /* play time: 30 frames to the second */
        {0xbf009,4,{0x48,0xc1,0xee,0x24},{0x48,0xc1,0xee,0x25}},                                    /* (its divisions by 30, now 60) */
        {0xbf01f,7,{0x48,0xc1,0xe9,0x24,0x6b,0xc9,0x1e},{0x48,0xc1,0xe9,0x25,0x6b,0xc9,0x3c}},
        /* Footsteps and the other events of an animation happen on the frame within 1/30 s after their
         * time, which at 60 is two frames. */
        {0x891060,4,{0x89,0x88,0x08,0x3d},{0x89,0x88,0x88,0x3c}},
        {0x892144,4,{0x89,0x88,0x08,0x3d},{0x89,0x88,0x88,0x3c}},
        {0x892cfc,4,{0x89,0x88,0x08,0x3d},{0x89,0x88,0x88,0x3c}},
        /* Steps of 1/30 a frame in single functions. */
        {0x89a9fc,8,{0x89,0x88,0x08,0xbd,0x89,0x88,0x08,0x3d},{0x89,0x88,0x88,0xbc,0x89,0x88,0x88,0x3c}},
        {0x87d230,16,{0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d},{0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c}},
        {0x8819e0,16,{0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d},{0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c}},
        {0x8819f0,16,{0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d},{0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c}},
        {0x8925f0,16,{0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d,0x89,0x88,0x08,0x3d},{0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c,0x89,0x88,0x88,0x3c}},
        /* The camera's moves, in frames: one to another place (Devil's Eye), one that finds its own (each
         * now adds a half, 0x891290, instead of a one), the fade from one camera to another. */
        {0xce78,8,{0xc5,0xf2,0x58,0x0d,0xac,0x2e,0x86,0x00},{0xc5,0xf2,0x58,0x0d,0x10,0x44,0x88,0x00}},
        {0xbf52,8,{0xc5,0xfa,0x58,0x05,0xd2,0x3a,0x86,0x00},{0xc5,0xfa,0x58,0x05,0x36,0x53,0x88,0x00}},
        {0x8700a8,4,{0x00,0x00,0x80,0xbf},{0x00,0x00,0x00,0xbf}},
        /* What goes a part of the way that is left at each frame: 1/5 (cameras), 1/10 (colours). */
        {0x86fd80,4,{0xcd,0xcc,0x4c,0x3e},{0x8f,0x36,0xd8,0x3d}},
        {0x870144,4,{0xcd,0xcc,0x4c,0x3e},{0x8f,0x36,0xd8,0x3d}},
        {0x8701e4,4,{0xcd,0xcc,0x4c,0x3e},{0x8f,0x36,0xd8,0x3d}},
        {0x894600,16,{0xcd,0xcc,0xcc,0x3d,0xcd,0xcc,0xcc,0x3d,0xcd,0xcc,0xcc,0x3d,0xcd,0xcc,0xcc,0x3d},{0x76,0x31,0x52,0x3d,0x76,0x31,0x52,0x3d,0x76,0x31,0x52,0x3d,0x76,0x31,0x52,0x3d}},
        {0x894620,16,{0xcd,0xcc,0xcc,0x3d,0xcd,0xcc,0xcc,0x3d,0xcd,0xcc,0xcc,0x3d,0xcd,0xcc,0xcc,0x3d},{0x76,0x31,0x52,0x3d,0x76,0x31,0x52,0x3d,0x76,0x31,0x52,0x3d,0x76,0x31,0x52,0x3d}},
        /* Fades with a fixed part a frame: the marks on things, effects, a scene's captions. */
        {0x8973d0,4,{0xcd,0xcc,0xcc,0x3d},{0xcd,0xcc,0x4c,0x3d}},
        {0x8973d8,4,{0xcd,0xcc,0xcc,0xbd},{0xcd,0xcc,0x4c,0xbd}},
        {0x2ee67b,8,{0xc5,0xfa,0x58,0x05,0x65,0x8d,0x5a,0x00},{0xc5,0xfa,0x58,0x05,0x4d,0x8d,0x5a,0x00}}, /* the 1/10 beside it is also a speed */
        {0x8973f0,4,{0xcd,0xcc,0xcc,0xbd},{0xcd,0xcc,0x4c,0xbd}},
        {0x897910,4,{0x8f,0xc2,0xf5,0xbc},{0x8f,0xc2,0x75,0xbc}},
        {0x8768b4,12,{0xcd,0xcc,0x4c,0x3e,0x0a,0xd7,0x23,0x3d,0x0a,0xd7,0x23,0xbd},{0xcd,0xcc,0xcc,0x3d,0x0a,0xd7,0xa3,0x3c,0x0a,0xd7,0xa3,0xbc}},
        {0x89e340,4,{0x00,0x00,0x00,0x3f},{0x00,0x00,0x80,0x3f}}, /* the pad's rumble: 60ths of a second to frames */
    };
    if (deception_game_fps()!=60) return;
    if (!hooked) { puts("Frame rate: not the code this runner knows; it stays at 30 FPS"); return; }
    for (size_t i=0;i<sizeof(edits)/sizeof(*edits);++i)
        if (memcmp(image+edits[i].at,edits[i].original,edits[i].size)) { puts("Frame rate: not the code this runner knows; it stays at 30 FPS"); return; }
    for (size_t i=0;i<sizeof(edits)/sizeof(*edits);++i) write_code(image+edits[i].at,edits[i].changed,edits[i].size);
    game_sixty=1;
    puts("Frame rate: 60 FPS (experimental, settings.ini game_fps=60)");
}

/* DECEPTION_TRACE_ENTRY=<offset>:<size>[,...] (hex offset, decimal size): logs each call of a function: the
 * game's frame, its first three arguments and where it was called from. `size` bytes of whole instructions,
 * 5 or more and none relative to rip, are moved from its start. A development aid. */
static ABI void trace_entry(uint64_t at, uint64_t a, uint64_t b, uint64_t c, uint64_t from) {
    int32_t frame;
    memcpy(&frame,game_image+0xab5168,4);
    printf("Entry: %d 0x%llx %llx %llx %llx from 0x%llx\n",frame,(unsigned long long)at,(unsigned long long)a,
           (unsigned long long)b,(unsigned long long)c,(unsigned long long)(from-(uint64_t)(uintptr_t)game_image));
}
static void trace_entries(unsigned char *image) {
    const char *list=getenv("DECEPTION_TRACE_ENTRY");
    if (!list || !*list) return;
    unsigned char *p=runtime_image_map(65536,PROT_READ|PROT_WRITE|PROT_EXEC);
    for (const char *s=list; *s;) {
        char *end;
        const uint64_t site=strtoull(s,&end,16);
        if (end==s || *end!=':') break;
        const size_t size=strtoul(end+1,&end,10);
        s=*end ? end+1 : end;
        if (size<5 || size>40) continue;
        unsigned char *at=image+site;
        const uint64_t stub=(uint64_t)(uintptr_t)p, logger=(uint64_t)(uintptr_t)trace_entry, back=(uint64_t)(uintptr_t)(at+size);
        /* push rax,rcx,rdx,rsi,rdi,r8,r9,r10,r11; sub rsp,32; movups [rsp],xmm0; movups [rsp+16],xmm1 */
        static const unsigned char save[]={0x50,0x51,0x52,0x56,0x57,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53,0x48,0x83,0xec,0x20,
                                           0x0f,0x11,0x04,0x24,0x0f,0x11,0x4c,0x24,0x10,
                                           0x48,0x89,0xd1,0x48,0x89,0xf2,0x48,0x89,0xfe,       /* mov rcx,rdx; mov rdx,rsi; mov rsi,rdi */
                                           0x4c,0x8b,0x44,0x24,0x68,0x48,0xbf};                /* mov r8,[rsp+104]; mov rdi,site */
        memcpy(p,save,sizeof(save)); p+=sizeof(save);
        memcpy(p,&site,8); p+=8;
        *p++=0x48; *p++=0xb8; memcpy(p,&logger,8); p+=8; *p++=0xff; *p++=0xd0;                 /* mov rax,logger; call rax */
        static const unsigned char restore[]={0x0f,0x10,0x04,0x24,0x0f,0x10,0x4c,0x24,0x10,0x48,0x83,0xc4,0x20,
                                              0x41,0x5b,0x41,0x5a,0x41,0x59,0x41,0x58,0x5f,0x5e,0x5a,0x59,0x58};
        memcpy(p,restore,sizeof(restore)); p+=sizeof(restore);
        memcpy(p,at,size); p+=size;
        *p++=0xff; *p++=0x25; memset(p,0,4); p+=4; memcpy(p,&back,8); p+=8;
        unsigned char jump[5]={0xe9};
        const int64_t to=(int64_t)(stub-(uint64_t)(uintptr_t)(at+5));
        const int32_t rel=(int32_t)to;
        if (to!=rel) { puts("Trace: stub out of rel32 reach"); continue; }
        memcpy(jump+1,&rel,4);
        write_code(at,jump,sizeof(jump));
    }
}

/* loader.c, before the game's code starts: the changes to the image above, then the call traces. */
void runtime_game_patch(unsigned char *image) {
    game_image=image;
    title_entries(image);
    skip_intro(image);
    whole_shadows(image);
    skip_carry_over(image);
    sixty_fps(image);
    poke(image);
    trace_entries(image);
    const char *list=getenv("DECEPTION_TRACE_CALLS");
    if (!list || !*list) return;
    unsigned char *stubs=runtime_image_map(65536,PROT_READ|PROT_WRITE|PROT_EXEC), *p=stubs;
    for (const char *s=list; *s && p+128<stubs+65536;) {
        char *end;
        const uint64_t site=strtoull(s,&end,16);
        if (end==s) break;
        s=*end ? end+1 : end;
        unsigned char *at=image+site;
        if (at[0]!=0xe8) { printf("Trace: no call rel32 at 0x%llx\n",(unsigned long long)site); continue; }
        int32_t rel; memcpy(&rel,at+1,4);
        const uint64_t callee=(uint64_t)(uintptr_t)(at+5+rel), logger=(uint64_t)(uintptr_t)trace_return;
        unsigned char *stub=p;
        static const unsigned char head[]={0x48,0x83,0xec,0x08, 0xff,0x15,0x02,0x00,0x00,0x00, 0xeb,0x08}; /* sub rsp,8; call [rip+2]; jmp +8 */
        memcpy(p,head,sizeof(head)); p+=sizeof(head);
        memcpy(p,&callee,8); p+=8;
        static const unsigned char save[]={0x48,0x83,0xc4,0x08, 0x50,0x51,0x52,0x56,0x57,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53};
        memcpy(p,save,sizeof(save)); p+=sizeof(save);              /* add rsp,8; push rax..r11 */
        *p++=0x48; *p++=0xbf; memcpy(p,&site,8); p+=8;             /* mov rdi, site */
        *p++=0x48; *p++=0x89; *p++=0xc6;                           /* mov rsi, rax */
        *p++=0x48; *p++=0xb8; memcpy(p,&logger,8); p+=8;           /* mov rax, logger */
        *p++=0xff; *p++=0xd0;                                      /* call rax */
        static const unsigned char restore[]={0x41,0x5b,0x41,0x5a,0x41,0x59,0x41,0x58,0x5f,0x5e,0x5a,0x59,0x58,0xc3};
        memcpy(p,restore,sizeof(restore)); p+=sizeof(restore);
        const int64_t to=(int64_t)(stub-(at+5));
        if (to!=(int32_t)to) { puts("Trace: stub out of rel32 reach"); continue; }
        rel=(int32_t)to;
#ifdef _WIN32
        DWORD old;
        VirtualProtect(at,5,PAGE_EXECUTE_READWRITE,&old);
        memcpy(at+1,&rel,4);
        VirtualProtect(at,5,old,&old);
#else
        unsigned char *page=(unsigned char *)((uintptr_t)at&~(uintptr_t)4095);
        mprotect(page,8192,PROT_READ|PROT_WRITE|PROT_EXEC);
        memcpy(at+1,&rel,4);
        mprotect(page,8192,PROT_READ|PROT_EXEC);
#endif
        printf("Trace: call at 0x%llx traced\n",(unsigned long long)site);
    }
}
