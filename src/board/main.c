#include "board.h"
#include "bootctl.h"
#include "cx7.h"
#include "hal.h"
#include "n32g43x.h"

int main(void)
{
    board_init();
    board_can_init(0); /* accept all (we only listen to the bus); CAN TX is what the amp needs */
    board_uart_init(38400);
    cx7_init(hal_ms());
    board_watchdog_init();

    uint32_t confirmed = 0;
    for (;;) {
        uint32_t now = hal_ms();
        uint8_t b;
        while (board_uart_getc(&b)) cx7_on_uart_byte(b, now);

        uint16_t id;
        uint8_t d[8], len;
        while (board_can_recv(&id, d, &len)) { (void)id; (void)d; }

        cx7_tick(now);

        if (!confirmed && now >= BOOT_CONFIRM_MS) { /* ran fine this long: not a crash loop */
            board_boot_confirm();
            confirmed = 1;
        }
        board_watchdog_kick();
        __WFI(); /* SysTick (1 ms) or the UART wakes us */
    }
}
