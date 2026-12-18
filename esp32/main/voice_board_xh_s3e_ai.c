/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */


/* XH-S3E-AI V1.0 (MINI ESP32-S3-N16R8) voice board.
 *
 * There is no codec or audio front-end chip on this board: a digital
 * I2S microphone and an I2S speaker amplifier (MAX98357A style) wire
 * straight to the ESP32-S3, which is the I2S clock master for both
 * directions, on separate simplex buses exactly as the vendor firmware
 * drives them (xiaozhi-esp32's NoAudioCodecSimplex for its
 * bread-compact-wifi board, whose pin map this board follows):
 *
 *   mic:     WS GPIO4, SCK GPIO5, DIN GPIO6 (left slot, 32-bit slots)
 *   speaker: DOUT GPIO7, BCLK GPIO15, LRCK GPIO16
 *
 * The amplifier has no enable or gain pin in the pin map, so volume is
 * a software gain applied to the samples on their way out, and the
 * amplifier is always on. There is no echo cancellation, so calls stay
 * half duplex, and no hardware mute switch. The board's volume keys
 * (GPIO40 up, GPIO39 down) are read by voice_board_dial_steps() below
 * and reach the volume through the SDK's dial path in voice.c.
 */
#include "voice_board.h"

#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_log.h"

#ifndef CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
#error "voice_board_xh_s3e_ai.c requires CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI"
#endif

#define XH_MIC_WS    4
#define XH_MIC_SCK   5
#define XH_MIC_DIN   6
#define XH_SPK_DOUT  7
#define XH_SPK_BCLK  15
#define XH_SPK_LRCK  16
#define XH_VOL_UP    40
#define XH_VOL_DOWN  39

/* The microphone is quiet at conversational distance: its 24-bit output
 * leaves the top bits of the 16-bit sample the SDK keeps near zero, and
 * voice notes arrived too faint to transcribe reliably. Shifting three
 * more bits in gives +18 dB; samples that would overflow saturate
 * instead of wrapping. */
#define XH_MIC_GAIN_SHIFT 3

#define CHUNK 320

static const char *TAG = "link.xh-s3e";
static i2s_chan_handle_t s_mic, s_spk;
static int32_t s_raw[CHUNK];
static bool s_mic_on;
static bool s_ready;
static int s_volume = 60;

esp_err_t voice_board_mic_start(void) {
    if (!s_ready || !s_mic) return ESP_ERR_INVALID_STATE;
    if (s_mic_on) return ESP_OK;
    esp_err_t err = i2s_channel_enable(s_mic);
    if (err == ESP_OK) s_mic_on = true;
    return err;
}

void voice_board_mic_stop(void) {
    if (!s_mic_on) return;
    i2s_channel_disable(s_mic);
    s_mic_on = false;
}

size_t voice_board_mic_read(int16_t *pcm, size_t frames, int *peak) {
    *peak = 0;
    if (!s_ready || !s_mic_on || frames == 0) return 0;
    if (frames > CHUNK) frames = CHUNK;
    size_t bytes = 0;
    esp_err_t err = i2s_channel_read(s_mic, s_raw, frames * sizeof(int32_t), &bytes, 500);
    if (err != ESP_OK) return 0;
    size_t count = bytes / sizeof(int32_t);
    for (size_t i = 0; i < count; i++) {
        /* The mic delivers 24 bits left-aligned in the 32-bit slot; the
         * gain shift keeps more of them (see XH_MIC_GAIN_SHIFT). */
        int32_t gained = s_raw[i] >> (16 - XH_MIC_GAIN_SHIFT);
        if (gained > INT16_MAX) gained = INT16_MAX;
        if (gained < INT16_MIN) gained = INT16_MIN;
        int16_t sample = (int16_t)gained;
        pcm[i] = sample;
        int magnitude = sample == INT16_MIN ? 32768 : sample < 0 ? -sample : sample;
        if (magnitude > *peak) *peak = magnitude;
    }
    return count;
}

esp_err_t voice_board_speaker_write(const int32_t *frames, size_t count) {
    if (!s_ready || !s_spk) return ESP_ERR_INVALID_STATE;
    /* The player produces 48 kHz stereo, which is this bus's rate, so
     * frames go out as they arrive; only the software volume gain is
     * applied, in chunks so the player's task stack stays free. */
    int32_t out[32 * 2];
    while (count) {
        size_t n = count > 32 ? 32 : count;
        for (size_t i = 0; i < n * 2; i++) {
            out[i] = (int32_t)((int64_t)frames[i] * s_volume / 100);
        }
        size_t bytes = n * 2 * sizeof(int32_t);
        size_t written = 0;
        esp_err_t err = i2s_channel_write(s_spk, out, bytes, &written, 1000);
        if (err != ESP_OK) return err;
        if (written != bytes) return ESP_ERR_TIMEOUT;
        frames += n * 2;
        count -= n;
    }
    return ESP_OK;
}

void voice_board_amp(bool on) {
    /* No amplifier enable pin in this board's pin map; it is always on. */
    (void)on;
}

void voice_board_set_volume(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    if (percent != s_volume) ESP_LOGI(TAG, "volume %d%%", percent);
    s_volume = percent;
}

/* Boot chime (rev5): two short tones straight to the speaker at init.
 * The speaker path on this board was never hardware-proven — voice-note
 * replies carry no speech audio in this SDK, so silence after a note
 * says nothing about the amplifier. Hearing this chime at power-up
 * proves I2S1, the amp and the speaker; not hearing it points at the
 * hardware path, not at call admission. */
static void boot_chime(void) {
    static const int freqs[] = {880, 1320};
    int32_t frames[240 * 2]; /* 5 ms of 48 kHz stereo per chunk */
    for (size_t t = 0; t < sizeof(freqs) / sizeof(freqs[0]); t++) {
        int phase = 0;
        int step = freqs[t] * 360 / VOICE_SPEAKER_RATE;
        for (int chunk = 0; chunk < 30; chunk++) { /* 150 ms per tone */
            for (int i = 0; i < 240; i++) {
                /* Triangle wave, ~1/4 full scale before volume gain. */
                int p = phase % 360;
                int32_t v = (p < 180 ? p - 90 : 270 - p) << 22;
                frames[2 * i] = v;
                frames[2 * i + 1] = v;
                phase += step;
            }
            if (voice_board_speaker_write(frames, 240) != ESP_OK) return;
        }
    }
    ESP_LOGI(TAG, "boot chime played (volume %d%%)", s_volume);
}

bool voice_board_muted(void) {
    return !s_ready;
}

bool voice_board_echo_cancelled(void) {
    return false;
}

/* The volume keys, reported as dial detents: voice.c's dial task polls
 * this every 20 ms and turns each step into 5% of volume, shown on the
 * status display and stored once the keys rest. A press counts once it
 * has read low for two polls (debounce); holding a key past 600 ms
 * repeats every 150 ms, so a long hold sweeps the volume. */
#define VOL_DEBOUNCE_READS 2
#define VOL_REPEAT_AFTER   30 /* polls held before repeating: 600 ms */
#define VOL_REPEAT_EVERY   8  /* polls between repeats: 160 ms */

typedef struct {
    int gpio;
    int step;      /* detents per press: +1 up, -1 down */
    int low_reads; /* consecutive polls read pressed */
    int held;      /* polls since the press counted */
    bool counted;  /* this press already gave its first step */
} vol_key_t;

static vol_key_t s_vol_keys[] = {
    { XH_VOL_UP,   +1, 0, 0, false },
    { XH_VOL_DOWN, -1, 0, 0, false },
};
static int s_vol_steps; /* detents waiting for the dial task */

int voice_board_dial_steps(void) {
    if (!s_ready) return 0;
    for (size_t i = 0; i < sizeof(s_vol_keys) / sizeof(s_vol_keys[0]); i++) {
        vol_key_t *key = &s_vol_keys[i];
        if (gpio_get_level(key->gpio) == 0) {   /* active low */
            key->low_reads++;
            if (key->low_reads < VOL_DEBOUNCE_READS) continue;
            if (!key->counted) {
                key->counted = true;
                key->held = 0;
                s_vol_steps += key->step;
            } else if (++key->held >= VOL_REPEAT_AFTER &&
                       (key->held - VOL_REPEAT_AFTER) % VOL_REPEAT_EVERY == 0) {
                s_vol_steps += key->step;
            }
        } else {
            key->low_reads = 0;
            key->held = 0;
            key->counted = false;
        }
    }
    int steps = s_vol_steps;
    s_vol_steps = 0;
    return steps;
}

esp_err_t voice_board_init(void) {
    s_ready = false;
    s_mic_on = false;

    i2s_chan_config_t mic_chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    mic_chan.dma_desc_num = 6;
    mic_chan.dma_frame_num = CHUNK;
    mic_chan.auto_clear = true;
    esp_err_t err = i2s_new_channel(&mic_chan, NULL, &s_mic);
    i2s_std_config_t mic_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(VOICE_MIC_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                        I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = XH_MIC_SCK,
            .ws = XH_MIC_WS,
            .dout = I2S_GPIO_UNUSED,
            .din = XH_MIC_DIN,
        },
    };
    /* The microphone drives the left slot, as in the vendor firmware. */
    mic_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
    if (err == ESP_OK) err = i2s_channel_init_std_mode(s_mic, &mic_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "microphone I2S: %s", esp_err_to_name(err));
        return err;
    }

    i2s_chan_config_t spk_chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    spk_chan.dma_desc_num = 6;
    spk_chan.dma_frame_num = CHUNK;
    spk_chan.auto_clear = true;
    err = i2s_new_channel(&spk_chan, &s_spk, NULL);
    i2s_std_config_t spk_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(VOICE_SPEAKER_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = XH_SPK_BCLK,
            .ws = XH_SPK_LRCK,
            .dout = XH_SPK_DOUT,
            .din = I2S_GPIO_UNUSED,
        },
    };
    if (err == ESP_OK) err = i2s_channel_init_std_mode(s_spk, &spk_cfg);
    if (err == ESP_OK) err = i2s_channel_enable(s_spk);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "speaker I2S: %s", esp_err_to_name(err));
        return err;
    }

    /* The volume keys: inputs with pull-ups, pressed to ground. A failed
     * setup only loses the keys, not the audio, so it is not fatal. */
    gpio_config_t key_cfg = {
        .pin_bit_mask = (1ULL << XH_VOL_UP) | (1ULL << XH_VOL_DOWN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&key_cfg) != ESP_OK) {
        ESP_LOGW(TAG, "volume keys not available");
    }
    s_ready = true;
    boot_chime();
    ESP_LOGI(TAG, "XH-S3E-AI audio ready; BOOT is push-to-talk");
    return ESP_OK;
}
