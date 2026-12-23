#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "cx7.h"
#include "hal.h"

static const uint8_t vol20[] = {
    0x5A, 0xA5, 0x0D, 0x91, 0x09, 0x56, 0x4F, 0x4C, 0x20, 0x32, 0x30,
    0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0xD9
};
static const uint8_t mute[] = {
    0x5A, 0xA5, 0x0D, 0x91, 0x09, 0x4D, 0x55, 0x54, 0x45, 0x20, 0x20,
    0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0xE1
};
static const uint8_t ad_vol1[] = {0x5A, 0xA5, 0x02, 0xAD, 0x01, 0x01, 0xB0};
static const uint8_t hour[18] = {0x5A, 0xA5, 0x0D, 0x91, 0x83, [17] = 0x20};
static const uint8_t minute[18] = {0x5A, 0xA5, 0x0D, 0x91, 0x84, [17] = 0x21};
static const uint8_t zero[18] = {0x5A, 0xA5, 0x0D, 0x91, 0x85, [17] = 0x22};

static struct can_frame {
    uint32_t at;
    uint16_t id;
    uint8_t len, data[8];
} can[64];
static struct uart_frame {
    uint8_t len, data[18];
} uart[64];
static size_t can_count, uart_count;
static uint32_t tick_at;

int hal_can_send(uint16_t id, const uint8_t *d, uint8_t len)
{
    assert(id == 0x285 || id == 0x3F0 || id == 0x28F);
    assert(can_count < sizeof can / sizeof can[0]);
    assert(len == (id == 0x285 ? 1 : 8));
    can[can_count].at = tick_at;
    can[can_count].id = id;
    can[can_count].len = len;
    memcpy(can[can_count++].data, d, len);
    return 1;
}

void hal_uart_send(const uint8_t *d, uint8_t len)
{
    assert(uart_count < sizeof uart / sizeof uart[0]);
    assert(len <= sizeof uart[0].data);
    uart[uart_count].len = len;
    memcpy(uart[uart_count++].data, d, len);
}

static void start(uint32_t now)
{
    cx7_init(now);
    can_count = uart_count = 0;
    assert(cx7_get_rx_frames() == 0 && cx7_get_tx_frames() == 0);
    assert(cx7_get_last_rx_ms() == 0);
}

static void tick(uint32_t now)
{
    tick_at = now;
    cx7_tick(now);
}

static void feed(const uint8_t *data, size_t len, uint32_t now)
{
    for (size_t i = 0; i < len; i++) cx7_on_uart_byte(data[i], now);
}

static void status(uint8_t vol, uint8_t balance, uint8_t fade, uint8_t bass,
                   uint8_t treble, uint8_t autopilot)
{
    const uint8_t expected[] = {0x5A, 0xA5, 8, 0xA6, vol, balance, fade, bass, 0,
                                treble, 0, autopilot};
    assert(uart_count != 0);
    const struct uart_frame *f = &uart[uart_count - 1];
    assert(f->len == sizeof expected + 1);
    if (f->data[4] != vol)
        fprintf(stderr, "A6 volume: got %u, expected %u\n", (unsigned)f->data[4], (unsigned)vol);
    assert(memcmp(f->data, expected, sizeof expected) == 0);
    unsigned sum = 0;
    for (size_t i = 2; i < sizeof expected; i++) sum += f->data[i];
    assert(f->data[sizeof expected] == (uint8_t)(sum - 1));
}

static const struct can_frame *nth_can(uint16_t id, size_t n)
{
    for (size_t i = 0; i < can_count; i++) {
        if (can[i].id == id && n-- == 0) return &can[i];
    }
    return NULL;
}

static void settings(size_t n, uint8_t vol, uint8_t balance, uint8_t fade,
                     uint8_t tones, uint8_t pilot)
{
    const uint8_t expected[] = {0xD8 | pilot, 1, vol, balance, 0x80 | fade,
                                0x74, tones, 0};
    const struct can_frame *f = nth_can(0x3F0, n);
    assert(f != NULL && memcmp(f->data, expected, sizeof expected) == 0);
}

static void text(const char *s, uint32_t now)
{
    uint8_t frame[18] = {0x5A, 0xA5, 13, 0x91, 9};
    size_t len = strlen(s);
    assert(len <= 12);
    memset(frame + 5, ' ', 12);
    memcpy(frame + 5, s, len);
    unsigned sum = 0;
    for (size_t i = 2; i < 17; i++) sum += frame[i];
    frame[17] = (uint8_t)(sum - 1);
    feed(frame, sizeof frame, now);
}

static void test_audio(void)
{
    start(0);
    feed(vol20, sizeof vol20, 1);
    assert(uart_count == 1 && "HiWorld VOL 20 must emit A6 status");
    status(29, 16, 16, 16, 16, 0);
    assert(cx7_get_rx_frames() == 1 && cx7_get_last_rx_ms() == 1);
    tick(1);
    assert(can_count == 1 && can[0].id == 0x285 && can[0].data[0] == 0x40);
    tick(20);
    assert(nth_can(0x3F0, 0) == NULL);
    tick(21);
    settings(0, 29, 16, 16, 0x88, 0);

    feed(mute, sizeof mute, 22);
    status(0, 16, 16, 16, 16, 0);
    tick(41);
    settings(1, 0, 16, 16, 0x88, 0);
    feed(mute, sizeof mute, 42);
    feed(ad_vol1, sizeof ad_vol1, 43);
    status(0, 16, 16, 16, 16, 0);
    tick(61);
    assert(nth_can(0x3F0, 2) == NULL);
    text("VOL 1", 62);
    status(1, 16, 16, 16, 16, 0);
    tick(62);
    settings(2, 1, 16, 16, 0x88, 0);
    text("VOL 1", 63);
    tick(82);
    assert(nth_can(0x3F0, 3) == NULL);
    text("VOL 36", 83);
    tick(83);
    settings(3, 63, 16, 16, 0x88, 0);
    feed(ad_vol1, sizeof ad_vol1, 84);
    tick(103);
    settings(4, 1, 16, 16, 0x88, 0);

    static const uint8_t menus[][7] = {
        {0x5A, 0xA5, 2, 0xAD, 2, 24, 0xC8},
        {0x5A, 0xA5, 2, 0xAD, 3, 8, 0xB9},
        {0x5A, 0xA5, 2, 0xAD, 4, 22, 0xC8},
        {0x5A, 0xA5, 2, 0xAD, 6, 10, 0xBE},
        {0x5A, 0xA5, 2, 0xAD, 7, 1, 0xB6}
    };
    for (size_t i = 0; i < sizeof menus / sizeof menus[0]; i++) {
        size_t before = uart_count;
        feed(menus[i], sizeof menus[i], 104 + (uint32_t)i);
        assert(uart_count == before + 1);
    }
    status(1, 24, 8, 22, 10, 1);
    tick(122);
    assert(nth_can(0x3F0, 5) == NULL);
    tick(123);
    settings(5, 1, 24, 8, 0xE2, 1);
    size_t before = uart_count;
    tick(249);
    assert(uart_count == before);
    tick(250);
    assert(uart_count == before + 1 && cx7_get_tx_frames() == uart_count);
    status(1, 24, 8, 22, 10, 1);

    feed(mute, sizeof mute, 251);
    feed(hour, sizeof hour, 252);
    feed(vol20, 9, 253);
    start(300);
    feed(vol20 + 9, sizeof vol20 - 9, 301);
    assert(cx7_get_rx_frames() == 0 && uart_count == 0);
    tick(300);
    tick(320);
    settings(0, 0, 16, 16, 0x88, 0);
    tick(550);
    status(0, 16, 16, 16, 16, 0);
    assert(nth_can(0x28F, 0) == NULL);
}

static void test_volume_curve(void)
{
    static const struct {
        const char *input;
        uint8_t expected;
    } curve[] = {
        {"VOL 0", 0}, {"VOL 1", 1}, {"VOL 12", 12}, {"VOL 13", 14},
        {"VOL 18", 25}, {"VOL 24", 38}, {"VOL 30", 50}, {"VOL 36", 63}
    };
    for (size_t i = 0; i < sizeof curve / sizeof curve[0]; i++) {
        start(0);
        text(curve[i].input, 1);
        tick(1);
        tick(21);
        settings(0, curve[i].expected, 16, 16, 0x88, 0);
        if (curve[i].expected == 0 && uart_count == 0) tick(250);
        status(curve[i].expected, 16, 16, 16, 16, 0);
    }
}

static void test_volume_rejection_and_ad(void)
{
    static const uint8_t ad_vol63[] = {0x5A, 0xA5, 2, 0xAD, 1, 63, 0xEE};
    start(0);
    text("VOL 24", 1);
    tick(1);
    tick(21);
    settings(0, 38, 16, 16, 0x88, 0);
    size_t before = uart_count;
    text("VOL 37", 41);
    tick(41);
    assert(uart_count == before && nth_can(0x3F0, 1) == NULL);
    text("VOL -1", 61);
    tick(61);
    assert(uart_count == before && nth_can(0x3F0, 1) == NULL);
    tick(250);
    assert(uart_count == before + 1);
    status(38, 16, 16, 16, 16, 0);
    tick(3001);
    assert(nth_can(0x285, 1) != NULL && nth_can(0x285, 1)->data[0] == 0);
    assert(nth_can(0x28F, 0) == NULL);

    before = uart_count;
    feed(ad_vol63, sizeof ad_vol63, 3002);
    assert(uart_count == before + 1);
    status(63, 16, 16, 16, 16, 0);
    tick(3002);
    tick(3022);
    settings(1, 63, 16, 16, 0x88, 0);
}

static void test_scanner(void)
{
    static const uint8_t overlap[] = {0xFD, 5, 0x84, 7, 42, 0xBA, 0x5A, 0xA5,
                                      14, 0x5A, 0xA5, 9, 0x00, 0x5A};
    static const uint8_t ignored[][7] = {
        {0x5A, 0xA5, 2, 0xAD, 1, 64, 0xEF},
        {0x5A, 0xA5, 2, 0xAD, 2, 7, 0xB7},
        {0x5A, 0xA5, 2, 0xAD, 3, 25, 0xCA},
        {0x5A, 0xA5, 2, 0xAD, 4, 23, 0xC9},
        {0x5A, 0xA5, 2, 0xAD, 6, 9, 0xBD},
        {0x5A, 0xA5, 2, 0xAD, 7, 2, 0xB7},
        {0x5A, 0xA5, 2, 0xAD, 5, 16, 0xC3},
        {0x5A, 0xA5, 2, 0x91, 0x83, 0, 0x15},
        {0x5A, 0xA5, 2, 0xFF, 0x83, 0, 0x83}
    };
    static const uint8_t empty_ad[] = {0x5A, 0xA5, 0, 0xAD, 0xAC};
    uint8_t bad_hour[18];
    start(0);
    feed(overlap, sizeof overlap, 1);
    feed(vol20, sizeof vol20 - 1, 2);
    assert(uart_count == 0 && cx7_get_rx_frames() == 0);
    feed(vol20 + sizeof vol20 - 1, 1, 3);
    assert(uart_count == 1 && cx7_get_rx_frames() == 1);
    status(29, 16, 16, 16, 16, 0);
    tick(3);
    tick(23);

    feed(empty_ad, sizeof empty_ad, 1000);
    for (size_t i = 0; i < sizeof ignored / sizeof ignored[0]; i++)
        feed(ignored[i], sizeof ignored[i], 1000);
    text("VOL 64", 1001);
    text("VOL 020", 1001);
    text("VOL 2 0", 1001);
    text("VOL +2", 1001);
    text("VOL ", 1001);
    text("MUTE x", 1001);
    memcpy(bad_hour, hour, sizeof hour);
    bad_hour[16] = 1;
    feed(bad_hour, sizeof bad_hour, 1002); /* bad checksum */
    bad_hour[17]++;
    feed(bad_hour, sizeof bad_hour, 1003); /* valid checksum, invalid tail */
    feed(zero, sizeof zero, 1004);
    assert(cx7_get_rx_frames() == 19 && cx7_get_last_rx_ms() == 1004);
    assert(uart_count == 1);
    tick(3002);
    status(29, 16, 16, 16, 16, 0);
    tick(3003);
    assert(nth_can(0x285, 1) != NULL && nth_can(0x285, 1)->data[0] == 0);
    assert(nth_can(0x28F, 0) == NULL);

    feed(ad_vol1, sizeof ad_vol1, 3010);
    tick(3010);
    text("", 4000);
    assert(uart_count == 3); /* spaces refresh liveness without status/control */
    tick(6010);
    assert(nth_can(0x285, 3) == NULL);
    settings(2, 1, 16, 16, 0x88, 0);
    tick(7000);
    assert(nth_can(0x285, 3) != NULL && nth_can(0x285, 3)->data[0] == 0);
}

static void clock_frame(size_t n, uint32_t at, uint8_t mask)
{
    const struct can_frame *f = nth_can(0x28F, n);
    const uint8_t expected[] = {0x80, 0, 0, 0, 0, 0, 0, mask};
    assert(f != NULL && f->at == at && memcmp(f->data, expected, sizeof expected) == 0);
    assert(nth_can(0x28F, n + 1) == NULL);
}

static void test_clock(void)
{
    start(0);
    feed(zero, sizeof zero, 5);
    tick(5);
    assert(nth_can(0x28F, 0) == NULL);
    feed(hour, sizeof hour, 10);
    tick(10);
    clock_frame(0, 10, 0x10);
    feed(hour, sizeof hour, 15);
    feed(minute, sizeof minute, 16);
    tick(59);
    assert(nth_can(0x28F, 1) == NULL);
    tick(60);
    clock_frame(1, 60, 0x10);
    tick(109);
    assert(nth_can(0x28F, 2) == NULL);
    tick(110);
    clock_frame(2, 110, 0);
    tick(209);
    assert(nth_can(0x28F, 3) == NULL);
    feed(hour, sizeof hour, 210);
    tick(210);
    clock_frame(3, 210, 0x10);
    tick(270); /* late tick must not shorten the following interval */
    clock_frame(4, 270, 0x10);
    tick(270);
    tick(319);
    assert(nth_can(0x28F, 5) == NULL);
    tick(320);
    clock_frame(5, 320, 0);
    tick(1200);
    feed(minute, sizeof minute, 1210);
    tick(1210);
    clock_frame(6, 1210, 8);
    tick(1260);
    clock_frame(7, 1260, 8);
    tick(1310);
    clock_frame(8, 1310, 0);
    feed(zero, sizeof zero, 1350);
    tick(5500);
    assert(nth_can(0x28F, 9) == NULL);
    assert(nth_can(0x285, 1) != NULL && nth_can(0x285, 1)->data[0] == 0x40);
    status(0, 16, 16, 16, 16, 0);

    start(UINT32_MAX - 25u);
    feed(minute, sizeof minute, UINT32_MAX - 25u);
    tick(UINT32_MAX - 25u);
    clock_frame(0, UINT32_MAX - 25u, 8);
    tick(23);
    assert(nth_can(0x28F, 1) == NULL);
    tick(24);
    clock_frame(1, 24, 8);
    tick(73);
    assert(nth_can(0x28F, 2) == NULL);
    tick(74);
    clock_frame(2, 74, 0);
}

int main(void)
{
    test_audio();
    test_volume_curve();
    test_volume_rejection_and_ad();
    test_scanner();
    test_clock();
    puts("test_cx7_hiworld: OK");
    return 0;
}
