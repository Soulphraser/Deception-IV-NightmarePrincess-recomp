/* C interface of the GPU library (gpu/): shadPS4's Liverpool/Vulkan video core,
 * GnmDriver, VideoOut and kernel event queues, adapted to the native loader. */
#ifndef DECEPTION_GPU_H
#define DECEPTION_GPU_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const char *title;          /* window title */
    const char *serial;         /* CUSA id, names the pipeline cache */
    const char *user_dir;       /* pipeline cache/logs directory */
    uint32_t sdk_version;       /* from the eboot's procparam */
    uint32_t psf_attributes;    /* param.sfo ATTRIBUTE */
    int32_t width, height;      /* initial window size */
    const char *splash;         /* start-up picture (the dump's sce_sys/pic1.png), NULL: none */
} DeceptionGpuConfig;
/* Registers kernel event queues (needed with or without graphics). */
void deception_gpu_register_kernel(void);
/* Creates window, Vulkan device, presenter and GPU command processor. */
int deception_gpu_init(const DeceptionGpuConfig *config);
/* Function for an imported NID ("NID#lib#mod"), or 0 when the GPU library does not provide it. */
uintptr_t deception_gpu_resolve(const char *scoped_nid);
/* Called first by the loader's SIGSEGV handler: 1 when a GPU page-tracking fault was handled. */
int deception_gpu_handle_fault(void *ucontext, void *address);
/* Keyboard text entry through the game window (IME dialog). begin returns 0 when
 * no window exists; poll returns 0 typing, 1 confirmed, 2 cancelled (UTF-8 text). */
int deception_gpu_text_input_begin(const char *initial_utf8, const char *prompt_utf8);
int deception_gpu_text_input_poll(char *out_utf8, uint64_t size);
/* A list for the player to choose from, drawn over the game (save list). images: a PNG path per
 * item drawn beside it (NULL array or entry: none). begin: 0 when no window exists.
 * poll: -1 while open, -2 cancelled, else the chosen index. */
int deception_gpu_choice_begin(const char *title, const char *const *items, const char *const *images, int count, int focus);
int deception_gpu_choice_poll(void);
/* Confirmation with a separate preview of the new save; PNG data is decoded before returning. */
int deception_gpu_choice_confirm(const char *title, const char *const *items, int count, int focus,
                                 const unsigned char *png, uint64_t size, const char *caption, const char *unavailable);
/* 1 while a dialog (save list, text entry) is shown: the game's pad input is held neutral. */
int deception_gpu_overlay_captures_input(void);
/* Opens the Display Settings panel (F10, or Select or Start held for 2 s: runtime_pad.c); 1 while it is open. */
void deception_display_settings_open(void);
int deception_display_settings_is_open(void);
/* Asks "Exit Deception?" (No focused); Yes closes the game as closing its window does. Any thread. */
void deception_exit_prompt_open(void);
/* The title menu's UPLOAD DATA and DOWNLOAD DATA read SETTINGS and EXIT GAME from now on. */
void deception_gpu_title_labels(void);
/* Ends the game as closing its window does (any thread). */
void deception_gpu_request_quit(void);
/* 1 when settings.ini hdr (DECEPTION_HDR) is on: the video out offers BT.2020 PQ when the display
 * has an HDR10 surface, and the game then outputs HDR. Valid once deception_gpu_init returned. */
int deception_hdr(void);
/* 1 when settings.ini skip_intro (DECEPTION_SKIP_INTRO, default on) is on: the game starts at its
 * title screen (src/runtime_game.c, skip_intro). Valid once deception_gpu_init returned. */
int deception_skip_intro(void);
/* 1 while settings.ini recorder is on (it can change while the game runs): src/runtime_recorder.c. */
int deception_recorder(void);
/* 1 while the settings smooth the picture themselves (anti_aliasing fxaa or smaa). */
int deception_anti_aliasing(void);
/* settings.ini game_fps: 30, or 60 (experimental). Read once, before the game starts. */
int deception_game_fps(void);
/* sceCommonDialogInitialize ran (runtime_services.c): the upstream dialog libraries check it. */
void deception_gpu_common_dialog_initialized(void);
/* Speaker layout for the game's 7.1 audio (settings.ini audio_channels): 0 automatic (the
 * device's), 1 stereo, 2 5.1, 3 7.1. Read when an audio port is opened. */
int deception_gpu_audio_channels(void);
/* The game's volume now, 0 to 1 (settings.ini volume; 0 while mute_unfocused silences it). */
float deception_gpu_audio_gain(void);
/* settings.ini stick_deadzone and vibration, in percent. */
int deception_gpu_stick_deadzone(void);
int deception_gpu_vibration(void);
/* The controller in use, for button_icons=auto (any thread): 0 PlayStation (or none), 1 Xbox and
 * other pads, 2 Steam Deck, 3 Nintendo Switch. */
void deception_gpu_controller(int family);
/* Number of symbols registered by the vendored libraries (diagnostics). */
unsigned deception_gpu_symbol_count(void);
/* Yields of threads waiting for guest memory copies (CPU report). */
unsigned long long deception_gpu_copy_yields(void);
/* Frames handed to the presenter since start (hang dump). */
unsigned long long deception_gpu_flips(void);
/* A notice in the corner for `milliseconds` (any thread; the runtime's messages to the player). */
void deception_gpu_notice(const char *text, int milliseconds);
/* Trophy unlocked (any thread): its name as a notice in the corner. The other arguments are kept
 * for the runtime's call: id, description and PNG icon. */
void deception_gpu_toast_trophy(int id, const char *title, const char *detail, const unsigned char *png,
                                 uint64_t png_size);
/* A trophy of the game for the trophy list (F2) and the unlock card: grade 0 platinum, 1 gold,
 * 2 silver, 3 bronze; called for each once the game registers its trophies, and again on unlock. */
void deception_gpu_set_trophy(int id, int grade, const char *title, const char *detail, int unlocked);
#ifdef __cplusplus
}
#endif
#endif
