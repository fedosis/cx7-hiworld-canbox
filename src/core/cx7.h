/*
 * Mazda CX-7 HiWorld canbox core (hardware-free; talks only through hal.h).
 *
 * App UART 38400 8N1 (USART1 PA9/PA10):
 *   [0x5A] [0xA5] [LEN] [CMD] [DATA..] [CHK], 0 <= LEN = len(DATA) <= 13,
 *   CHK = (LEN + CMD + sum(DATA) - 1) & 0xFF.
 *   radio -> box: 0x91 VOL/MUTE text or HOUR/MIN; 0xAD amplifier menu.
 *   box -> radio: 0xA6 [volume, balance, fade, bass, 0, treble, 0, AudioPilot]
 *                 on audio changes, valid menu input and every 250 ms.
 * CAN 125 kbit/s (PA11/PA12):
 *   0x3F0 amplifier settings, 0x285 wake/sleep, 0x28F bench-only clock pulses.
 */
#ifndef CX7_H
#define CX7_H

#include <stdint.h>

void cx7_init(uint32_t now);
void cx7_on_uart_byte(uint8_t ch, uint32_t now);
void cx7_tick(uint32_t now);

uint32_t cx7_get_rx_frames(void);
uint32_t cx7_get_tx_frames(void);
uint32_t cx7_get_last_rx_ms(void);

#endif
