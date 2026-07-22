#include <stdint.h>

#include "cm3.h"
#include "sensor_task.h"
#include "uart.h"

/* Simulates a slow-moving sensor (e.g. a temperature reading) by ramping
 * a value up and down between 20 and 40 - plausible degC range, and a
 * visibly-changing signal for a demo without needing real hardware. */
void sensor_task_main(void)
{
    uint8_t value = 20;
    int8_t step = 1;

    for (;;) {
        uint8_t frame[SENSOR_FRAME_LEN] = {
            SENSOR_FRAME_START,
            SENSOR_ID_TEMP,
            value,
            (uint8_t)(SENSOR_ID_TEMP + value), /* checksum */
        };

        /* Same shared-UART rule as the other tasks: disable interrupts
         * for the duration of the write so a tick can't preempt mid-frame
         * and interleave another task's bytes inside it. */
        irq_disable();
        uart_write_bytes(frame, SENSOR_FRAME_LEN);
        irq_enable();

        if (value >= 40) {
            step = -1;
        } else if (value <= 20) {
            step = 1;
        }
        value = (uint8_t)(value + step);

        __asm__ volatile("wfi");
    }
}
