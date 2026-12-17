// ============================================================================
//  libretro_core.cpp — ядро libretro для Apollo 2in1 (SPLB20)
//  Рендер: SVG-фейс из папки рома (face_render). lcd_layout.h / lcd_bg.h не нужны.
// ============================================================================

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <cmath>
#include <algorithm>
#include <array>
#include <vector>

#include <libretro.h>
#include "SPLB20Core.h"

#include "brick_config.h"
#include "face_render.h"

#ifndef FB_W
#define FB_W 696
#endif
#ifndef FB_H
#define FB_H 858
#endif

#define LCD_BIT_MSB_FIRST 0

static const unsigned AUDIO_RATE    = 44100;
static const int      SAMPLES_FRAME = AUDIO_RATE / 60;
static const int16_t  BUZZER_AMP    = 8192;
static const uint32_t DEFAULT_CLOCK = 360000;

static SPLB20Core* core = nullptr;
static std::vector<uint8_t> romData;

static retro_environment_t        environ_cb      = nullptr;
static retro_video_refresh_t      video_cb        = nullptr;
static retro_audio_sample_batch_t audio_batch_cb  = nullptr;
static retro_input_poll_t         input_poll_cb   = nullptr;
static retro_input_state_t        input_state_cb  = nullptr;

static std::vector<uint32_t> frameBuf;
static int16_t  audioBuf[SAMPLES_FRAME * 2];
static double   sndPhase = 0.0;
static int      outW = FB_W, outH = FB_H;

static uint8_t btnPressed = 0;

static const struct {
    unsigned    pad_id;
    unsigned    key;
    uint8_t     paMask;
} keyMap[] = {
    { RETRO_DEVICE_ID_JOYPAD_B, RETROK_z, 0x02 },  // btnMode
    { RETRO_DEVICE_ID_JOYPAD_A, RETROK_x, 0x04 },  // btnEnter
    { RETRO_DEVICE_ID_JOYPAD_Y, RETROK_c, 0x08 },  // btnExit
    { RETRO_DEVICE_ID_JOYPAD_X, RETROK_v, 0x10 },  // btnRev
};
static const int KEYMAP_N = (int)(sizeof(keyMap) / sizeof(keyMap[0]));

static const int TURBO_LEVELS[] = { 1, 2, 5, 15, 60 };
static const int TURBO_LEVEL_COUNT =
    (int)(sizeof(TURBO_LEVELS) / sizeof(TURBO_LEVELS[0]));
static int turboIdx = 0;

#define FACE_TEST_ALL_ON 0   // 1 = зажечь весь экран для проверки рендера

static void render() {
    if (face_ready()) {
        uint8_t lcd[0x40];
#if FACE_TEST_ALL_ON
        memset(lcd, 0xFF, sizeof(lcd));
#else
        memset(lcd, 0, sizeof(lcd));
        if (core) {
            const std::array<uint8_t, 0x40> l = core->getLCDRAM();
            memcpy(lcd, l.data(), 0x40);
#if LCD_BIT_MSB_FIRST
            for (int i = 0; i < 0x40; i++) {
                uint8_t v = lcd[i]; lcd[i] = 0;
                for (int k = 0; k < 8; k++) if (v & (1 << k)) lcd[i] |= (1 << (7 - k));
            }
#endif
        }
#endif
        face_frame(lcd, frameBuf.data());
    } else {
        memset(frameBuf.data(), 0, frameBuf.size() * sizeof(uint32_t));
    }
    if (video_cb)
        video_cb(frameBuf.data(), outW, outH, outW * sizeof(uint32_t));
}

static void runAndSample(int turboMult) {
    bool mute = (turboMult > 1);
    int  target = (int)(DEFAULT_CLOCK / 60) * turboMult;
    int  ran = 0, guard = 0;

    for (int s = 0; s < SAMPLES_FRAME; s++) {
        int cycleTarget = (int)(((int64_t)(DEFAULT_CLOCK / 60) * (int64_t)(s + 1) *
                                 turboMult) / SAMPLES_FRAME);
        int acc = 0;
        while (ran + acc < cycleTarget) {
            int c = core->clock();
            if (c == 0) {
                if (++guard > 64) break;
            } else {
                guard = 0;
                acc += c;
            }
        }
        ran += acc;

        int16_t v = 0;
        double f = mute ? 0.0 : (double)core->buzzerFrequency();
        if (f > 0.0) {
            sndPhase += f / AUDIO_RATE;
            if (sndPhase >= 1.0) sndPhase -= (int)sndPhase;
            v = (sndPhase < 0.5) ? BUZZER_AMP : -BUZZER_AMP;
        } else {
            sndPhase = 0.0;
        }
        audioBuf[s * 2 + 0] = v;
        audioBuf[s * 2 + 1] = v;
    }
}

static void filename_of(const char *path, char *out, size_t n) {
    const char *s1 = strrchr(path, '/'), *s2 = strrchr(path, '\\');
    const char *s = (s2 > s1) ? s2 + 1 : (s1 ? s1 + 1 : path);
    snprintf(out, n, "%s", s);
}

static void setup_face(const brick_config *cfg) {
    face_free();
    if (cfg && face_load(cfg->face_path, cfg->motion_blur,
                         cfg->ghost_segments, cfg->shadow) == 0) {
        outW = face_width();
        outH = face_height();
    } else {
        outW = FB_W; outH = FB_H;
    }
    frameBuf.assign((size_t)outW * outH, 0xFF000000u);
}

bool retro_load_game(const struct retro_game_info* info) {
    if (!info || !info->path) return false;

    unsigned fmt = RETRO_PIXEL_FORMAT_XRGB8888;
    if (environ_cb)
        environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt);

    const char *path = info->path;
    size_t len = strlen(path);
    bool isBrick = len >= 6 && !strcasecmp(path + len - 6, ".brick");

    brick_config cfg;
    memset(&cfg, 0, sizeof cfg);
    bool found = false;

    if (isBrick) {
        found = (brick_load_one(path, &cfg) == 0);
    } else {
        char dir[1024];
        brick_dir_of(path, dir, sizeof dir);
        if (brick_scan(dir) > 0) {
            char want[512];
            filename_of(path, want, sizeof want);
            for (int i = 0; i < g_brick_count && !found; i++) {
                char have[512];
                filename_of(g_bricks[i].rom_path, have, sizeof have);
                if (!strcasecmp(want, have)) { cfg = g_bricks[i]; found = true; }
            }
        }
    }

    if (found && cfg.rom_path[0] && !isBrick) {
        FILE *f = fopen(cfg.rom_path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
            romData.resize((size_t)sz);
            if (fread(romData.data(), 1, (size_t)sz, f) != (size_t)sz) romData.clear();
            fclose(f);
        }
    } else {
        romData.assign((const uint8_t*)info->data,
                       (const uint8_t*)info->data + info->size);
    }

    setup_face(found ? &cfg : nullptr);

    uint32_t clk = found ? cfg.clock : DEFAULT_CLOCK;
    core = new SPLB20Core(romData, (int)clk, false);
    return true;
}

void retro_set_environment(retro_environment_t cb)               { environ_cb = cb; }
void retro_set_video_refresh(retro_video_refresh_t cb)           { video_cb = cb; }
void retro_set_audio_sample(retro_audio_sample_t cb)             { (void)cb; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
void retro_set_input_poll(retro_input_poll_t cb)                 { input_poll_cb = cb; }
void retro_set_input_state(retro_input_state_t cb)               { input_state_cb = cb; }
void retro_set_controller_port_device(unsigned, unsigned)        {}

void retro_get_system_info(struct retro_system_info* info) {
    memset(info, 0, sizeof(*info));
    info->library_name     = "BrickEmu Apollo 2in1";
    info->library_version  = "1.2";
    info->need_fullpath    = true;
    info->valid_extensions = "bin|rom|brick";
    info->block_extract    = false;
}

void retro_get_system_av_info(struct retro_system_av_info* info) {
    memset(info, 0, sizeof(*info));
    info->geometry.base_width   = outW;
    info->geometry.base_height  = outH;
    info->geometry.max_width    = outW;
    info->geometry.max_height   = outH;
    info->geometry.aspect_ratio = (float)outW / (float)outH;
    info->timing.fps            = 60.0;
    info->timing.sample_rate    = (double)AUDIO_RATE;
}

void retro_init(void) {
    memset(audioBuf, 0, sizeof(audioBuf));
}

void retro_deinit(void) {
    delete core; core = nullptr;
    face_free();
}

void retro_reset(void) {
    delete core;
    core = nullptr;
    if (!romData.empty())
        core = new SPLB20Core(romData, DEFAULT_CLOCK, false);
}

void retro_unload_game(void) {
    delete core;
    core = nullptr;
}

unsigned retro_api_version(void) { return RETRO_API_VERSION; }
unsigned retro_get_region(void)  { return RETRO_REGION_NTSC; }

void*  retro_get_memory_data(unsigned) { return nullptr; }
size_t retro_get_memory_size(unsigned) { return 0; }
void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned, bool, const char*) {}
bool retro_load_game_special(unsigned,
                             const struct retro_game_info*, size_t) { return false; }

size_t retro_serialize_size(void)  { return 0; }
bool retro_serialize(void*, size_t) { return false; }
bool retro_unserialize(const void*, size_t) { return false; }

void retro_run(void) {
    if (input_poll_cb)
        input_poll_cb();

    if (core) {
        uint8_t pressed = 0;
        for (int i = 0; i < KEYMAP_N; i++) {
            bool down =
                (input_state_cb &&
                 input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, keyMap[i].pad_id)) ||
                (input_state_cb &&
                 input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, keyMap[i].key));
            if (down) pressed |= keyMap[i].paMask;
        }
        core->setPortAInput(pressed & 0x3F);
        btnPressed = pressed;

        static unsigned prevTurbo = 0;
        unsigned turboKeys = 0;
        if (input_state_cb &&
            input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_f))
            turboKeys |= 1;
        if (input_state_cb &&
            input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, RETROK_g))
            turboKeys |= 2;
        unsigned just = turboKeys & ~prevTurbo;
        prevTurbo = turboKeys;

        if (just & 2) {
            turboIdx = (turboIdx + 1) % TURBO_LEVEL_COUNT;
            char buf[64];
            snprintf(buf, sizeof(buf), "Turbo: x%d", TURBO_LEVELS[turboIdx]);
            struct retro_message msg = { buf, 180 };
            if (environ_cb)
                environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &msg);
        }
        int turboMult = (turboKeys & 1) ? TURBO_LEVELS[turboIdx] : 1;

        runAndSample(turboMult);
    }

    render();

    if (audio_batch_cb)
        audio_batch_cb(audioBuf, SAMPLES_FRAME);
}
