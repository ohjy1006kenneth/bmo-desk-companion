#include "task_mlx90641_stream.h"

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "task_console.h"
#include "task_mlx90641_capture.h"   // for mlx_get_latest_frame()
#include "cyhal_uart.h"
#include "cyhal_syspm.h"

static TaskHandle_t s_stream_task = NULL;
static volatile bool s_running = false;
static volatile uint32_t s_baud = 460800;
static volatile uint32_t s_fps = 8;

/* Packet format:
   [0]=0xA5 [1]=0x5A
   [2..3]=len (little endian)  payload length bytes
   [4]=type (1=frame,2=control)
   payload...
   (no CRC for now; frame counter detects drops)
*/
#define SYNC0 0xA5
#define SYNC1 0x5A
#define TYPE_FRAME   1
#define TYPE_CONTROL 2
#define CTRL_STOP    1
#define CTRL_KEEPALIVE 0x10

static volatile uint32_t s_frames_sent = 0;
static volatile uint32_t s_keepalives_sent = 0;

static void uart_put_u8(uint8_t b)
{
    cyhal_uart_putc(&console_uart_obj, b);
}

static void uart_put_u16_le(uint16_t v)
{
    uart_put_u8((uint8_t)(v & 0xFF));
    uart_put_u8((uint8_t)((v >> 8) & 0xFF));
}

static void uart_put_u32_le(uint32_t v)
{
    uart_put_u8((uint8_t)(v & 0xFF));
    uart_put_u8((uint8_t)((v >> 8) & 0xFF));
    uart_put_u8((uint8_t)((v >> 16) & 0xFF));
    uart_put_u8((uint8_t)((v >> 24) & 0xFF));
}

static void uart_put_i16_le(int16_t v)
{
    uart_put_u16_le((uint16_t)v);
}

static void stream_send_control(uint8_t cmd)
{
    const uint16_t payload_len = 1;

    uart_put_u8(SYNC0);
    uart_put_u8(SYNC1);
    uart_put_u16_le(payload_len);
    uart_put_u8(TYPE_CONTROL);
    uart_put_u8(cmd);
}

/* Poll one byte (non-blocking-ish). Returns true if a byte was read. */
static bool uart_try_get_u8(uint8_t *out)
{
    uint32_t v = 0;
    cy_rslt_t rslt = cyhal_uart_getc(&console_uart_obj, (uint8_t *)&v, 1);
    if (rslt == CY_RSLT_SUCCESS)
    {
        *out = (uint8_t)v;
        return true;
    }
    return false;
}

/* Detect STOP control packet: A5 5A <len=1> <type=2> <cmd=1> */
static bool stream_check_for_stop(void)
{
    static uint8_t state = 0;
    static uint16_t len = 0;
    static uint8_t type = 0;
    static uint8_t cmd = 0;

    uint8_t b;
    while (uart_try_get_u8(&b))
    {
        switch (state)
        {
            case 0: state = (b == SYNC0) ? 1 : 0; break;
            case 1: state = (b == SYNC1) ? 2 : 0; break;
            case 2: len = b; state = 3; break;
            case 3: len |= ((uint16_t)b << 8); state = 4; break;
            case 4: type = b; state = 5; break;
            case 5:
                cmd = b;
                /* Expect len==1 (just cmd), type==control, cmd==STOP */
                state = 0;
                if (type == TYPE_CONTROL && len == 1 && cmd == CTRL_STOP)
                {
                    return true;
                }
                break;
            default:
                state = 0;
                break;
        }
    }
    return false;
}

static void stream_send_frame(const mlx_frame_t *f)
{
    /* payload = frame_count(4) + ta(2) + pixels(384) = 390 bytes */
    const uint16_t payload_len = 4 + 2 + (MLX_PIXELS * 2);

    uart_put_u8(SYNC0);
    uart_put_u8(SYNC1);
    uart_put_u16_le(payload_len);
    uart_put_u8(TYPE_FRAME);

    uart_put_u32_le(f->frame_count);
    uart_put_i16_le(f->ta_centiC);

    for (int i = 0; i < MLX_PIXELS; i++)
    {
        uart_put_i16_le(f->pixels_centiC[i]);
    }
}

static void task_stream(void *arg)
{
    (void)arg;

    TickType_t last = xTaskGetTickCount();
    bool was_running = false;   // tracks previous state
    TickType_t last_keepalive = 0;

    /* Keep the full frame buffer off the task stack */
    static mlx_frame_t f;

    while (1)
    {
        bool running = s_running;    // snapshot

        /* Put this right near the top of the loop */
        if (running && !was_running)
        {
            last = xTaskGetTickCount();   // reset schedule base on start
            last_keepalive = last;
        }
        was_running = running;

        if (!running)
        {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        /* Allow host to stop streaming even when CLI RX is disabled */
        if (stream_check_for_stop())
        {
            mlxstream_stop();
            continue;
        }

        /* Ensure we emit at least one packet per loop while running */
        bool have = mlx_get_latest_frame(&f) && f.valid;
        if (have)
        {
            stream_send_frame(&f);
            s_frames_sent++;
        }
        else
        {
            /* Tiny keepalive packet to prove we're in stream mode (1Hz) */
            TickType_t now = xTaskGetTickCount();
            if ((now - last_keepalive) >= pdMS_TO_TICKS(1000))
            {
                stream_send_control(CTRL_KEEPALIVE);
                s_keepalives_sent++;
                last_keepalive = now;
            }
        }

        // Recompute period every loop so fps changes take effect:
        uint32_t fps = (s_fps == 0) ? 1 : s_fps;
        uint32_t period_ms = 1000u / fps;
        if (period_ms == 0) period_ms = 1;
        TickType_t period = pdMS_TO_TICKS(period_ms);
        if (period == 0) period = 1;   // safety

        vTaskDelayUntil(&last, period);
    }
}

void task_mlx90641_stream_init(void)
{
    if (s_stream_task != NULL)
    {
        return;
    }

    task_print("\r\nSTREAM INITIALIZED\r\n");
    xTaskCreate(task_stream, "MLXStream", configMINIMAL_STACK_SIZE * 8,
                NULL, configMAX_PRIORITIES - 7, &s_stream_task);
}

bool mlxstream_is_running(void)
{
    return s_running;
}

void mlxstream_start(uint32_t baud, uint32_t fps)
{
    s_baud = baud;
    s_fps = fps;

    /* Prevent deep sleep while streaming (SCB UART must keep running). */
    (void)cyhal_syspm_lock_deepsleep();

    /* Print ack at 115200 BEFORE switching */
    task_print("\r\nOK STREAM %lu %lufps\r\n", (unsigned long)baud, (unsigned long)fps);

    for (int i = 0; i < 200; i++)
    {
        cyhal_uart_putc(&console_uart_obj, 0x55);
    }

    s_running = true;
}

void mlxstream_stop(void)
{
    s_running = false;

    (void)cyhal_syspm_unlock_deepsleep();

    task_print("\r\nOK STOP\r\n-> ");
}