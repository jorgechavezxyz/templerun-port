#include "engine.h"
#include <pspkernel.h>
#include <pspctrl.h>
#include <psprtc.h>
#include <psppower.h>

static volatile int running = 1;
static float fps;

/* Sleep / wake: the power callback marks the console asleep, and on RESUME_COMPLETE records the wake time. The game
 * pauses itself (engine_take_wake), and file reads retry for a few seconds while the Memory Stick comes back
 * (engine_io_settling, used by res_load_file). */
static volatile int sleeping, woke, woke_loop;
static volatile SceInt64 wake_us = -100000000LL;
static int exit_cb(int a, int b, void *c) { running = 0; return 0; }
static int power_cb(int unknown, int flags, void *c) {
    if (flags & (PSP_POWER_CB_SUSPENDING | PSP_POWER_CB_STANDBY)) sleeping = 1;
    if (flags & PSP_POWER_CB_RESUME_COMPLETE) { sleeping = 0; woke = 1; woke_loop = 1; wake_us = sceKernelGetSystemTimeWide(); }
    return 0;
}
int engine_take_wake(void) { if (!woke) return 0; woke = 0; return 1; }
int engine_io_settling(void) { return sleeping || sceKernelGetSystemTimeWide() - wake_us < 4000000LL; }
static int cb_thread(SceSize args, void *argp) {
    sceKernelRegisterExitCallback(sceKernelCreateCallback("exit", exit_cb, NULL));
    scePowerRegisterCallback(-1, sceKernelCreateCallback("power", power_cb, NULL));
    sceKernelSleepThreadCB();
    return 0;
}

int engine_running(void) { return running; }
void engine_quit(void) { running = 0; }
float engine_fps(void) { return fps; }

void input_init(void) {
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
}

static float dead(float v) { return (v > 0.25f || v < -0.25f) ? v : 0.0f; }

void input_update(Input *in) {
    SceCtrlData pad;
    sceCtrlPeekBufferPositive(&pad, 1);
    unsigned int prev = in->held;
    in->held = pad.Buttons;
    in->pressed = in->held & ~prev;
    in->released = prev & ~in->held;
    in->ax = dead((pad.Lx - 128) / 128.0f);
    in->ay = dead((pad.Ly - 128) / 128.0f);
}

static double now_s(void) {
    u64 t; sceRtcGetCurrentTick(&t);
    return (double)t / sceRtcGetTickResolution();
}

int engine_run(const App *app) {
    scePowerSetClockFrequency(333, 333, 166);   /* full speed (the PSP boots homebrew at 222 MHz): every game on the PSP may use this */
    SceUID th = sceKernelCreateThread("cb", cb_thread, 0x11, 0xFA0, 0, 0);
    if (th >= 0) sceKernelStartThread(th, 0, 0);

    gfx_init();
    input_init();
    audio_init();
    if (app->init) app->init();

    const float step = app->step > 0 ? app->step : 1.0f / 60.0f;
    Input in = {0};
    double prev = now_s(), acc = 0, fps_t = 0;
    int frames = 0;

    while (running) {
        double t = now_s(), dt = t - prev;
        prev = t;
        if (woke_loop) { woke_loop = 0; dt = 0; acc = 0; in.held = 0xffffffff; }   /* just woke: no time jump, and buttons held through the sleep don't count as presses */
        if (dt > 0.1) dt = 0.1;                 /* a stall (Memory Stick read, etc.) slows the game for a moment instead of skipping it forward */
        acc += dt;
        input_update(&in);
        while (acc >= step) {                   /* fixed-step simulation */
            if (app->update) app->update(step, &in);
            in.pressed = in.released = 0;       /* edges count once */
            acc -= step;
        }
        if (app->render) app->render((float)(acc / step));
        frames++; fps_t += dt;
        if (fps_t >= 1.0) { fps = frames / fps_t; frames = 0; fps_t = 0; }
    }

    gfx_wait();                                 /* the last frame's list may still be drawing from textures freed below */
    if (app->shutdown) app->shutdown();
    audio_term();
    res_free_all();
    gfx_term();
    sceKernelExitGame();
    return 0;
}
