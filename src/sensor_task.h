#ifndef SENSOR_TASK_H
#define SENSOR_TASK_H

#include <stdint.h>

/* Frame format emitted by sensor_task_main(), interleaved on the same
 * UART0 stream as the ASCII demo-task lines:
 *
 *   [0] START     0xAA - never appears in the printable-ASCII text the
 *                        other tasks emit, so a reader can scan the raw
 *                        stream for this byte and resync after any noise.
 *   [1] SENSOR_ID  u8  - fixed per task; see SENSOR_ID_TEMP below.
 *   [2] VALUE      u8  - the simulated reading.
 *   [3] CHECKSUM   u8  - (SENSOR_ID + VALUE) mod 256. Not a CRC - good
 *                        enough to catch a frame torn by interleaving or
 *                        a truncated read, not a general data-integrity
 *                        mechanism. See docs/system-architecture.md in
 *                        project_4 for what this integration deliberately
 *                        leaves out.
 */
#define SENSOR_FRAME_START 0xAAu
#define SENSOR_FRAME_LEN   4u
#define SENSOR_ID_TEMP     0x01u

void sensor_task_main(void);

#endif /* SENSOR_TASK_H */
