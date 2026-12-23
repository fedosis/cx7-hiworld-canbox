#include "cx7.h"

#include <string.h>

#include "hal.h"

#define UART_SYNC_0 0x5Au
#define UART_SYNC_1 0xA5u
#define UART_DATA_MAX 13u
#define UART_OVERHEAD 5u
#define UART_FRAME_MAX (UART_DATA_MAX + UART_OVERHEAD)

#define CMD_TEXT 0x91u
#define CMD_SETTING 0xADu
#define CMD_AMP 0xA6u
#define TEXT_AUDIO 0x09u
#define TEXT_HOUR 0x83u
#define TEXT_MINUTE 0x84u

#define CLOCK_ID 0x28Fu
#define CLOCK_SPACING_MS 50u

#define AMP_SETTINGS_ID 0x3F0u
#define AMP_SETTINGS_DLC 8u
#define AMP_CONTROL_ID 0x285u
#define AMP_CONTROL_WAKE 0x40u
#define AMP_CONTROL_SLEEP 0x00u

#define AMP_FIRST_MS 20u
#define AMP_SPACING_MS 20u
#define AMP_REFRESH_MS 250u
#define AMP_TIMEOUT_MS 3000u
#define AMP_KEEPALIVE_MS 2000u

#define AMP_STATE_OFF 0u
#define AMP_STATE_WAKE 1u
#define AMP_STATE_RUN 2u

#define STATE_PERIOD_MS 250u

/* HU-scale amp state: centered fade/balance, flat bass/treble, volume 0. */
static uint8_t state_fade;
static uint8_t state_balance;
static uint8_t state_bass;
static uint8_t state_treble;
static uint8_t state_volume;
static uint8_t state_audiopilot;
static uint8_t muted;

static uint8_t link_state = AMP_STATE_OFF;
static uint8_t link_seen;
static uint8_t link_dirty;
static uint8_t hu_seen;
static uint32_t link_last_activity;
static uint32_t link_due;
static uint32_t keepalive_due;
static uint32_t tx_control;
static uint32_t tx_settings;

static uint8_t frame_buf[UART_FRAME_MAX];
static uint8_t frame_used;
static uint32_t rx_frames;
static uint32_t tx_frames;
static uint32_t last_rx_ms;
static uint32_t state_due;
static uint8_t clock_remaining;
static uint8_t clock_mask;
static uint32_t clock_due;

static uint8_t effective_volume(void)
{
    return muted ? 0u : state_volume;
}

static int set_volume(uint8_t requested, uint8_t mute)
{
    uint8_t before = effective_volume();
    int changed = state_volume != requested || muted != mute;
    state_volume = requested;
    muted = mute;
    if (effective_volume() != before) link_dirty = 1u;
    return changed;
}

static void set_value(uint8_t *field, uint8_t v)
{
    if (*field != v) {
        *field = v;
        link_dirty = 1u;
    }
}

static int amp_set(uint8_t func, uint8_t val)
{
    switch (func) {
    case 1u:
        if (val > 63u) return 0;
        set_volume(val, muted);
        break;
    case 2u:
    case 3u:
        if (val < 8u || val > 24u) return 0;
        set_value(func == 2u ? &state_balance : &state_fade, val);
        break;
    case 4u:
    case 6u:
        if (val < 10u || val > 22u) return 0;
        set_value(func == 4u ? &state_bass : &state_treble, val);
        break;
    case 7u:
        if (val > 1u) return 0;
        set_value(&state_audiopilot, val);
        break;
    default: return 0;
    }
    return 1;
}

static void amp_activity(uint32_t now)
{
    link_last_activity = now;
    link_seen = 1u;
    hu_seen = 1u;
}

static void amp_get_state(uint8_t state[8])
{
    state[0] = effective_volume();
    state[1] = state_balance;
    state[2] = state_fade;
    state[3] = state_bass;
    state[4] = 0u;
    state[5] = state_treble;
    state[6] = 0u;
    state[7] = state_audiopilot;
}

/* 0x3F0: b0.0 AudioPilot, b1.2 CenterPoint, b2[5:0] volume, b3[4:0] balance,
 * b4[4:0] fade, b5.2 amp on, b6[7:4] bass, b6[3:0] treble (HU value - 8), b7.0 band. */
static int amp_next(uint32_t now, uint16_t *id, uint8_t *d, uint8_t *len)
{
    static const uint8_t tmpl[8] = {0xD8u, 0x01u, 0x00u, 0x10u, 0x90u, 0x74u, 0x88u, 0x00u};
    uint32_t elapsed;

    if (!hu_seen) {
        /* Standalone (bench): no head-unit frames yet, keep the amp awake ourselves. */
        if (link_state == AMP_STATE_OFF) {
            *id = AMP_CONTROL_ID; *len = 1; d[0] = AMP_CONTROL_WAKE;
            link_state = AMP_STATE_WAKE;
            link_due = now;
            keepalive_due = now + AMP_KEEPALIVE_MS;
            tx_control++;
            return 1;
        }
        if (link_state == AMP_STATE_RUN && (int32_t)(now - keepalive_due) >= 0) {
            *id = AMP_CONTROL_ID; *len = 1; d[0] = AMP_CONTROL_WAKE;
            keepalive_due = now + AMP_KEEPALIVE_MS;
            tx_control++;
            return 1;
        }
    } else if (link_seen && (uint32_t)(now - link_last_activity) >= AMP_TIMEOUT_MS) {
        if (link_state != AMP_STATE_OFF) {
            *id = AMP_CONTROL_ID; *len = 1; d[0] = AMP_CONTROL_SLEEP;
            link_state = AMP_STATE_OFF;
            link_due = now;
            link_seen = 0u;
            link_dirty = 0u;
            tx_control++;
            return 1;
        }
        link_seen = 0u;
        link_dirty = 0u;
        return 0;
    }
    if (link_state == AMP_STATE_OFF) {
        if (!link_seen) return 0;
        *id = AMP_CONTROL_ID; *len = 1; d[0] = AMP_CONTROL_WAKE;
        link_state = AMP_STATE_WAKE;
        link_due = now;
        tx_control++;
        return 1;
    }
    elapsed = (uint32_t)(now - link_due);
    if (link_state == AMP_STATE_WAKE) {
        if (elapsed < AMP_FIRST_MS) return 0;
    } else if (!((link_dirty && elapsed >= AMP_SPACING_MS) || elapsed >= AMP_REFRESH_MS)) {
        return 0;
    }
    for (uint8_t i = 0; i < 8u; i++) d[i] = tmpl[i];
    d[0] = (uint8_t)(tmpl[0] | (state_audiopilot & 0x01u));
    d[2] = (uint8_t)(effective_volume() & 0x3Fu);
    d[3] = (uint8_t)((tmpl[3] & ~0x1Fu) | (state_balance & 0x1Fu));
    d[4] = (uint8_t)((tmpl[4] & ~0x1Fu) | (state_fade & 0x1Fu));
    d[6] = (uint8_t)((((state_bass - 8u) & 0x0Fu) << 4) | ((state_treble - 8u) & 0x0Fu));
    *id = AMP_SETTINGS_ID;
    *len = AMP_SETTINGS_DLC;
    link_state = AMP_STATE_RUN;
    link_due = now;
    link_dirty = 0u;
    tx_settings++;
    return 1;
}

/* ---------- HiWorld UART and clock input ---------- */

static uint8_t uart_checksum(const uint8_t *buf, uint8_t total)
{
    uint8_t sum = 0xffu;
    for (uint8_t i = 2u; i < total - 1u; i++) sum = (uint8_t)(sum + buf[i]);
    return sum;
}

static void uart_send_state(void)
{
    uint8_t buf[8u + UART_OVERHEAD] = {UART_SYNC_0, UART_SYNC_1, 8u, CMD_AMP};
    amp_get_state(buf + 4);
    buf[sizeof buf - 1u] = uart_checksum(buf, sizeof buf);
    tx_frames++;
    hal_uart_send(buf, sizeof buf);
}

static int all_bytes(const uint8_t *p, const uint8_t *end, uint8_t value)
{
    while (p != end) if (*p++ != value) return 0;
    return 1;
}

static void handle_audio_text(const uint8_t *text, uint32_t now)
{
    const uint8_t *end = text + UART_DATA_MAX - 1u;
    int changed;

    if (memcmp(text, "VOL ", 4u) == 0) {
        const uint8_t *p = text + 4;
        if (*p < '0' || *p > '9') return;
        uint8_t vol = (uint8_t)(*p++ - '0');
        if (*p >= '0' && *p <= '9') vol = (uint8_t)(vol * 10u + (*p++ - '0'));
        if (vol > 36u || !all_bytes(p, end, ' ')) return;
        /* Keep 1:1 through 12, then scale to full volume at 36. */
        if (vol > 12u) vol = (uint8_t)(12u + ((vol - 12u) * 51u + 12u) / 24u);
        changed = set_volume(vol, 0u);
    } else if (memcmp(text, "MUTE", 4u) == 0 && all_bytes(text + 4, end, ' ')) {
        changed = set_volume(state_volume, 1u);
    } else {
        /* Blank display text refreshes an existing link but cannot start one. */
        if ((link_seen || link_state != AMP_STATE_OFF) && all_bytes(text, end, ' '))
            amp_activity(now);
        return;
    }
    amp_activity(now);
    if (changed) uart_send_state();
}

static void clock_start(uint8_t mask, uint32_t now)
{
    /* A pending pulse lasts at least 100 ms: this also covers the entire 40 ms
     * duplicate window. Neither duplicates nor other keys restart the hold. */
    if (clock_remaining != 0u) return;
    clock_mask = mask;
    clock_remaining = 3u;
    clock_due = now;
}

static void clock_tick(uint32_t now)
{
    if (clock_remaining == 0u || (int32_t)(now - clock_due) < 0) return;
    uint8_t d[8] = {0x80u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    if (clock_remaining > 1u) d[7] = clock_mask;
    hal_can_send(CLOCK_ID, d, sizeof d);
    clock_remaining--;
    clock_due = now + CLOCK_SPACING_MS;
}

static void uart_handle(uint32_t now)
{
    uint8_t len = frame_buf[2];
    uint8_t cmd = frame_buf[3];
    const uint8_t *data = frame_buf + 4;

    rx_frames++;
    last_rx_ms = now;

    if (cmd == CMD_SETTING && len == 2u && amp_set(data[0], data[1])) {
        amp_activity(now);
        uart_send_state();
    } else if (cmd == CMD_TEXT && len == UART_DATA_MAX) {
        if (data[0] == TEXT_AUDIO) {
            handle_audio_text(data + 1, now);
        } else if ((data[0] == TEXT_HOUR || data[0] == TEXT_MINUTE) &&
                   all_bytes(data + 1, data + len, 0u)) {
            clock_start(data[0] == TEXT_HOUR ? 0x10u : 0x08u, now);
        }
    }
}

static void frame_shift(uint8_t n)
{
    for (uint8_t i = n; i < frame_used; i++) frame_buf[i - n] = frame_buf[i];
    frame_used = (uint8_t)(frame_used - n);
}

void cx7_on_uart_byte(uint8_t ch, uint32_t now)
{
    frame_buf[frame_used++] = ch;
    for (;;) {
        uint8_t total;
        if (frame_used == 0u) return;
        if (frame_buf[0] != UART_SYNC_0) { frame_shift(1u); continue; }
        if (frame_used < 2u) return;
        if (frame_buf[1] != UART_SYNC_1) { frame_shift(1u); continue; }
        if (frame_used < 3u) return;
        if (frame_buf[2] > UART_DATA_MAX) { frame_shift(1u); continue; }
        total = (uint8_t)(frame_buf[2] + UART_OVERHEAD);
        if (frame_used < total) return;
        if (uart_checksum(frame_buf, total) != frame_buf[total - 1u]) {
            frame_shift(1u);
            continue;
        }
        uart_handle(now);
        frame_shift(total);
    }
}

void cx7_init(uint32_t now)
{
    state_fade = state_balance = state_bass = state_treble = 16u;
    state_volume = state_audiopilot = muted = 0u;
    link_state = AMP_STATE_OFF;
    link_seen = link_dirty = hu_seen = 0u;
    link_last_activity = link_due = keepalive_due = 0u;
    tx_control = tx_settings = 0u;
    frame_used = 0u;
    rx_frames = tx_frames = last_rx_ms = 0u;
    state_due = now + STATE_PERIOD_MS;
    clock_remaining = clock_mask = 0u;
    clock_due = 0u;
}

void cx7_tick(uint32_t now)
{
    uint16_t id;
    uint8_t d[8];
    uint8_t len;

    if ((int32_t)(now - state_due) >= 0) {
        state_due = now + STATE_PERIOD_MS;
        uart_send_state();
    }
    clock_tick(now);
    if (amp_next(now, &id, d, &len)) hal_can_send(id, d, len);
}

uint32_t cx7_get_rx_frames(void) { return rx_frames; }
uint32_t cx7_get_tx_frames(void) { return tx_frames; }
uint32_t cx7_get_last_rx_ms(void) { return last_rx_ms; }
