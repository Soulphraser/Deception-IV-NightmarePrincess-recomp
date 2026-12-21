/* settings.ini skip_intro: from start to the title menu (NEW GAME / CONTINUE), where the player
 * takes over. The engine takes no switches for it, so the runner plays the start as a hurried
 * player would:
 *
 *   1. The KOEI TECMO and TECMO logos run on frames: the game advances its logic once per flip
 *      and flips every second vblank, so the vblank runs at FAST_HZ (about 1.5 s for the logos).
 *   2. The autosave notice ("This game saves data automatically...") waits for Cross: still fast,
 *      Cross is tapped until the title screen loads.
 *   3. The vblank goes back to normal as soon as the title screen's data loads (so the title and
 *      anything opened over it, such as the Display Settings page, run at 30 FPS), and "Press
 *      ANY button" gets one Cross TITLE_TAP_US later: the title menu opens with nothing chosen.
 *
 * The screens are recognised by the archive entries the game reads: COMMON_WINDOW_G1T (the
 * notice's window) and TITLEMENU_G1T in FILE_PS4/archive00.lnk. Each is found by name in the
 * archive's .h (an enum of the entries, in order) and placed with the archive's table of {offset,
 * size, packed size, flags} records after its 32-byte header. If GIVE_UP_US pass in a phase, the
 * runner stops helping and the game goes on as usual. */
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <time.h>
#include "gpu/deception_gpu.h"

/* "Press ANY button" ignores input while its screen builds up: with the fast vblank a tap 1.5 s
 * after its data loads was lost and 2.5 s was taken. The screen now builds up at the normal rate,
 * so the tap waits longer. One tap only, so a late one cannot also choose a menu entry. */
enum { FAST_HZ=600, GIVE_UP_US=20000000, TITLE_TAP_US=6000000, TAP_US=100000 };
enum { PHASE_OFF, PHASE_LOGOS, PHASE_NOTICE, PHASE_TITLE, PHASE_DONE };
static _Atomic int phase=PHASE_OFF;
static _Atomic uint64_t phase_since;
static uint64_t window_offset=UINT64_MAX, title_offset=UINT64_MAX;

static uint64_t now_us(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000+(uint64_t)t.tv_nsec/1000;
}
/* The offset of entry INDEX_K300_<name> of the archive at guest path `lnk` (its enum in `header`),
 * or UINT64_MAX. */
static uint64_t entry_offset(const char *lnk, const char *header, const char *name) {
    char host[1024];
    if (runtime_file_host_path(header,host,sizeof(host))) return UINT64_MAX;
    FILE *f=fopen(host,"rb");
    if (!f) return UINT64_MAX;
    char line[256], want[96];
    snprintf(want,sizeof(want),"INDEX_K300_%s,",name);
    long index=0, found=-1;
    while (found<0 && fgets(line,sizeof(line),f)) {
        const char *p=strstr(line,"INDEX_K300_");
        if (!p) continue;
        if (!strncmp(p,want,strlen(want))) found=index;
        ++index;
    }
    fclose(f);
    if (found<0 || runtime_file_host_path(lnk,host,sizeof(host)) || !(f=fopen(host,"rb"))) return UINT64_MAX;
    uint64_t record[4];
    const int ok=!fseek(f,32+found*32,SEEK_SET) && fread(record,8,4,f)==4;
    fclose(f);
    return ok ? record[0] : UINT64_MAX;
}
static void enter(int p, const char *why) {
    atomic_store(&phase_since,now_us());
    atomic_store(&phase,p);
    if (why) printf("Intro: %s\n",why);
}
static void finish(const char *why) {
    if (atomic_exchange(&phase,PHASE_DONE)==PHASE_DONE) return;
    deception_set_vblank_boost(0);
    printf("Intro: %s\n",why);
}

void runtime_intro_start(const char *app0) {
    if (!deception_skip_intro() || !app0) return;
    window_offset=entry_offset("/app0/FILE_PS4/archive00.lnk","/app0/FILE_PS4/archive00.h","COMMON_WINDOW_G1T");
    title_offset=entry_offset("/app0/FILE_PS4/archive00.lnk","/app0/FILE_PS4/archive00.h","TITLEMENU_G1T");
    if (window_offset==UINT64_MAX || title_offset==UINT64_MAX) {
        puts("Intro: the title screen's data is not where this game version has it; the intro plays");
        return;
    }
    deception_set_vblank_boost(FAST_HZ);
    enter(PHASE_LOGOS,"skipping to the title menu (settings.ini skip_intro=1)");
}

static int reads(uint64_t entry, uint64_t offset, uint64_t size) { return entry>=offset && entry<offset+size; }

/* runtime_file.c: the game read [offset, offset+size) of the file at guest_path. */
void runtime_intro_archive_read(const char *guest_path, uint64_t offset, uint64_t size) {
    const int p=atomic_load(&phase);
    if ((p!=PHASE_LOGOS && p!=PHASE_NOTICE) || strcmp(guest_path,"/app0/FILE_PS4/archive00.lnk")) return;
    if (p==PHASE_LOGOS && reads(window_offset,offset,size)) enter(PHASE_NOTICE,"logos done; confirming the autosave notice");
    else if (reads(title_offset,offset,size)) {
        deception_set_vblank_boost(0); /* the title screen at its own speed (30 FPS) */
        enter(PHASE_TITLE,"title screen reached; opening the title menu");
    }
}

/* runtime_pad.c, at each pad read: 1 while Cross should be held. */
int runtime_intro_cross(void) {
    const int p=atomic_load(&phase);
    if (p==PHASE_OFF || p==PHASE_DONE || p==PHASE_LOGOS) return 0;
    const uint64_t t=now_us()-atomic_load(&phase_since);
    if (p==PHASE_NOTICE) {
        if (t>GIVE_UP_US) { finish("the screen did not change after 20 s; the game goes on as usual"); return 0; }
        return t>=50000 && (t-50000)%150000<50000; /* short taps */
    }
    if (t<TITLE_TAP_US) return 0; /* one Cross on "Press ANY button", then the player's turn */
    if (t<TITLE_TAP_US+TAP_US) return 1;
    finish("title menu reached");
    return 0;
}

/* The title menu's UPLOAD DATA and DOWNLOAD DATA (PSN cross-save) open the Display Settings page
 * instead: offline they only ask "connect to PlayStation Network?" and then report being offline.
 * The menu is the game's own (labels in its textures), so the runner watches for what those
 * entries do first: an online check (sceNetCtlRegisterCallback, then NP state, then
 * sceNetCtlUnregisterCallback). On the title menu, that check opens Display Settings; once the
 * page is closed and the check is over, one Circle answers the game's question with "no", back to
 * the title menu. The title menu is the last game UI opened from LANG_JP/UI/Title (a dialog
 * window over it keeps it); any other screen's UI ends it, so online checks elsewhere stay as they
 * were. */
static _Atomic int on_title, redirect, check_done;
static _Atomic uint64_t redirect_since, closed_since;
enum { ANSWER_AFTER_US=400000 };

/* runtime_file.c: the game opened `guest` (a game file). */
void runtime_intro_file_opened(const char *guest) {
    const char *ui=strstr(guest,"/UI/");
    if (!ui || !strstr(guest,".swf")) return;
    ui+=4;
    static const char *const over_title[]={"Title/","CommonWindow/","CommonBigWindow/","CommonBlackOut/",
                                           "CommonCaption/","Resident/","Saving/","Announce/"};
    size_t i=0;
    while (i<sizeof(over_title)/sizeof(*over_title) && strncmp(ui,over_title[i],strlen(over_title[i]))) ++i;
    if (i==0) { if (!atomic_exchange(&on_title,1)) puts("Title menu: shown (UPLOAD DATA and DOWNLOAD DATA open Display Settings)"); }
    else if (i==sizeof(over_title)/sizeof(*over_title) && atomic_exchange(&on_title,0)) puts("Title menu: left");
}
/* runtime_services.c: sceNetCtlRegisterCallback, the start of the game's online check. */
void runtime_intro_online_check(void) {
    if (!atomic_load(&on_title) || atomic_load(&redirect)) return;
    atomic_store(&check_done,0);
    atomic_store(&closed_since,0);
    atomic_store(&redirect_since,now_us());
    atomic_store(&redirect,1);
    if (!deception_display_settings_is_open()) deception_display_settings_open();
    puts("Title menu: UPLOAD/DOWNLOAD DATA chosen; Display Settings opened in its place");
}
/* runtime_services.c: sceNetCtlUnregisterCallback, the end of the check. */
void runtime_intro_online_done(void) { atomic_store(&check_done,1); }
/* runtime_pad.c, at each pad read: 1 while Circle should be held (the "no" to the game's question). */
int runtime_intro_circle(void) {
    if (!atomic_load(&redirect)) return 0;
    const uint64_t now=now_us();
    if (now-atomic_load(&redirect_since)>120000000ull) { atomic_store(&redirect,0); return 0; } /* 2 min: give up */
    if (deception_display_settings_is_open() || !atomic_load(&check_done)) { atomic_store(&closed_since,0); return 0; }
    uint64_t closed=atomic_load(&closed_since);
    if (!closed) { atomic_store(&closed_since,now); return 0; }
    if (now-closed<ANSWER_AFTER_US) return 0;
    if (now-closed<ANSWER_AFTER_US+TAP_US) return 1;
    atomic_store(&redirect,0);
    puts("Title menu: Display Settings closed; the game's PSN question answered no");
    return 0;
}
