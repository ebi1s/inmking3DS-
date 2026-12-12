// inmking player for 3DS
// 起動すると埋め込まれた音楽(music.bin = Opus)をループ再生する
// A: 一時停止/再開   START: 終了

#include <3ds.h>
#include <citro2d.h>
#include <opusfile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include "music_bin.h"   // data/music.bin から自動生成される (music_bin, music_bin_size)

#define SAMPLE_RATE   48000
#define SAMPLES_PER_BUF 4096
#define CHANNELS      2
#define WAVEBUF_COUNT 3
#define BUF_BYTES     (SAMPLES_PER_BUF * CHANNELS * sizeof(int16_t))

static ndspWaveBuf waveBufs[WAVEBUF_COUNT];
static int16_t *audioData = NULL;
static OggOpusFile *opusFile = NULL;
static LightEvent audioEvent;
static volatile bool quitAudio = false;

static void audioCallback(void *arg) {
    (void)arg;
    if (quitAudio) return;
    LightEvent_Signal(&audioEvent);
}

// 1バッファ分をデコードして再生キューに積む(曲の最後まで行ったら先頭に戻る)
static void fill_buffer(ndspWaveBuf *wb) {
    int total = 0;
    while (total < SAMPLES_PER_BUF) {
        int16_t *dst = wb->data_pcm16 + total * CHANNELS;
        int room = (SAMPLES_PER_BUF - total) * CHANNELS;
        int got = op_read_stereo(opusFile, dst, room);
        if (got <= 0) {
            op_pcm_seek(opusFile, 0);   // ループ
            continue;
        }
        total += got;
    }
    wb->nsamples = total;
    DSP_FlushDataCache(wb->data_pcm16, BUF_BYTES);
    ndspChnWaveBufAdd(0, wb);
}

static C2D_TextBuf textBuf;

static void draw_str(const char *s, float x, float y, float scale, u32 color) {
    C2D_Text t;
    C2D_TextParse(&t, textBuf, s);
    C2D_TextOptimize(&t);
    C2D_DrawText(&t, C2D_WithColor, x, y, 0.0f, scale, scale, color);
}

int main(void) {
    gfxInitDefault();
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
    C2D_Prepare();
    C3D_RenderTarget *top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    C3D_RenderTarget *bot = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    textBuf = C2D_TextBufNew(1024);

    bool audioOk = false;
    char status[96] = "";

    // --- 音声の初期化 ---
    Result rc = ndspInit();
    if (R_FAILED(rc)) {
        snprintf(status, sizeof status, "音が出せません: sdmc:/3ds/dspfirm.cdc が必要です");
    } else {
        int err = 0;
        opusFile = op_open_memory(music_bin, music_bin_size, &err);
        if (!opusFile) {
            snprintf(status, sizeof status, "音楽データを開けません (%d)", err);
            ndspExit();
        } else {
            audioData = linearAlloc(BUF_BYTES * WAVEBUF_COUNT);
            if (!audioData) {
                snprintf(status, sizeof status, "メモリ不足");
                op_free(opusFile); opusFile = NULL;
                ndspExit();
            } else {
                LightEvent_Init(&audioEvent, RESET_ONESHOT);
                ndspSetOutputMode(NDSP_OUTPUT_STEREO);
                ndspChnReset(0);
                ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
                ndspChnSetRate(0, SAMPLE_RATE);
                ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
                float mix[12] = {0};
                mix[0] = 1.0f; mix[1] = 1.0f;
                ndspChnSetMix(0, mix);
                ndspSetCallback(audioCallback, NULL);

                memset(waveBufs, 0, sizeof waveBufs);
                for (int i = 0; i < WAVEBUF_COUNT; i++) {
                    waveBufs[i].data_vaddr = (u8 *)audioData + i * BUF_BYTES;
                    waveBufs[i].status = NDSP_WBUF_DONE;
                }
                audioOk = true;
                snprintf(status, sizeof status, "再生中");
            }
        }
    }

    bool paused = false;
    u32 white = C2D_Color32(255, 255, 255, 255);
    u32 bg    = C2D_Color32(30, 20, 80, 255);
    u32 pale  = C2D_Color32(200, 200, 255, 255);
    u32 red   = C2D_Color32(255, 120, 120, 255);

    while (aptMainLoop()) {
        hidScanInput();
        u32 down = hidKeysDown();
        if (down & KEY_START) break;

        if (audioOk) {
            if (down & KEY_A) {
                paused = !paused;
                ndspChnSetPaused(0, paused);
                snprintf(status, sizeof status, paused ? "一時停止中" : "再生中");
            }
            for (int i = 0; i < WAVEBUF_COUNT; i++) {
                if (waveBufs[i].status == NDSP_WBUF_DONE) fill_buffer(&waveBufs[i]);
            }
        }

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C2D_TextBufClear(textBuf);
        C2D_TargetClear(top, bg);
        C2D_SceneBegin(top);
        draw_str("inmking", 110, 90, 1.3f, white);
        C2D_TargetClear(bot, bg);
        C2D_SceneBegin(bot);
        draw_str(status, 12, 20, 0.5f, audioOk ? white : red);
        draw_str("A: 一時停止 / 再開", 12, 190, 0.5f, pale);
        draw_str("START: 終了", 12, 210, 0.5f, pale);
        C3D_FrameEnd(0);

        if (audioOk) {
            // 次のバッファが空くまで待つ(CPUを使いすぎない)
            gspWaitForVBlank();
        }
    }

    if (audioOk) {
        quitAudio = true;
        ndspChnReset(0);
        ndspExit();
        linearFree(audioData);
        op_free(opusFile);
    }
    C2D_TextBufDelete(textBuf);
    C2D_Fini();
    C3D_Fini();
    gfxExit();
    return 0;
}
