/* Recomp Achievements: the game's PS4 trophies as RecompLauncher achievements
 * (third_party/rl_achievements, github.com/elripalda/RecompAchievements, "native" source).
 *
 * The trophy code (runtime_services.c) defines each trophy once the game registers them (title,
 * requirement and a gamerscore from its grade: bronze 10, silver 30, gold 75, which the launcher
 * turns into 5, 10 and 25 points), then starts the channel and reports the ones the player already
 * has as earlier unlocks; each new unlock goes as it happens. The platinum (id 0) is left out, as for
 * PS3 lists: unlocking every other trophy is Mastered. Loading a game save is reported too (Ranked
 * rules). While the launcher shows its own unlock toast (it asks with "quiet"), the runtime's unlock
 * card is left out.
 *
 * Started without RecompLauncher (no RL_SESSION) and without Test Mode (RL_ACH_TEST), every call
 * does nothing and no thread is started. */
#include "runtime.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "rl_achievements.h"

static _Atomic int started;

static int wanted(void) {
    const char *session=getenv("RL_SESSION"), *test=getenv("RL_ACH_TEST");
    return (session && *session) || (test && *test);
}
/* rl_ach_frame about 30 times a second: the game's own frame rate. It reads the launcher's messages
 * (the "quiet" request, a dropped connection found again) and sends what waits. */
static void *frame_thread(void *arg) {
    (void)arg;
    const struct timespec tick={0,33333333};
    for (;;) {
        rl_ach_frame();
        nanosleep(&tick,NULL);
    }
    return NULL;
}

void runtime_ach_define(int id, int grade, const char *title, const char *detail) {
    if (id<=0 || !wanted()) return; /* the platinum is not an achievement of its own */
    static const uint32_t gamerscore[4]={0,75,30,10}; /* platinum, gold, silver, bronze */
    rl_ach_native_define((uint32_t)id,title,detail,gamerscore[grade<0 || grade>3 ? 3 : grade]);
}
void runtime_ach_start(void) {
    if (!wanted() || atomic_exchange(&started,1)) return;
    rl_ach_set_info("deception-iv-nightmareprincess-recomp",NULL); /* its id on recomplauncher.com */
    const int connected=rl_ach_init("ps4",NULL,NULL);
    printf("Achievements: Recomp Achievements %s\n",connected ? "connected to RecompLauncher" : "started (Test Mode or waiting for RecompLauncher)");
    pthread_t thread;
    if (!pthread_create(&thread,NULL,frame_thread,NULL)) pthread_detach(thread);
}
void runtime_ach_earlier(int id) { if (id>0 && atomic_load(&started)) rl_ach_native_earlier((uint32_t)id); }
void runtime_ach_unlocked(int id) {
    if (id<=0 || !atomic_load(&started)) return;
    rl_ach_native((uint32_t)id);
    printf("Achievements: trophy %d sent to RecompLauncher\n",id);
}
int runtime_ach_quiet(void) { return atomic_load(&started) && rl_ach_quiet_toasts(); }
void runtime_ach_save_loaded(void) { if (atomic_load(&started)) rl_ach_save_loaded(); }
