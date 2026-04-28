/**
 * @file pi_cli.c
 * @brief Raspberry Pi-facing CLI commands. See pi_cli.h for protocol.
 */

#include "pi_cli.h"

#include "task_console.h"
#include "task_imu.h"
#include "rotary_encoder.h"
#include "rc522.h"
#include "task_mlx90641_capture.h"
#include "task_servo.h"
#include "cy_scb_uart.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* Every handler produces exactly one \r\n-terminated line matching either
 *   OK[ key=value ...]
 *   ERR <reason>
 */

static TaskHandle_t s_pi_stream_task = NULL;
static volatile bool s_pi_stream_all_enabled = false;
static volatile uint32_t s_pi_stream_all_period_ms = 250;

static const char *enc_dir_str(encoder_direction_t d);

static void snapshot_snprint(char *buf, size_t len, const char *prefix)
{
    const char *orient = imu_orientation_str(imu_get_orientation());

    mlx_frame_t frame = {0};
    int human = 0;
    char avg_c[16] = "na";
    char ambient_c[16] = "na";

    if (mlx_get_latest_frame(&frame) && frame.valid)
    {
        float avg = mlx_frame_get_average_temp_C(&frame);
        float ambient = (float)frame.ta_centiC / 100.0f;
        int avg_whole = (int)avg;
        int avg_frac = (int)((avg - (float)avg_whole) * 100.0f);
        int amb_whole = (int)ambient;
        int amb_frac = (int)((ambient - (float)amb_whole) * 100.0f);

        if (avg_frac < 0) avg_frac = -avg_frac;
        if (amb_frac < 0) amb_frac = -amb_frac;

        snprintf(avg_c, sizeof(avg_c), "%d.%02d", avg_whole, avg_frac);
        snprintf(ambient_c, sizeof(ambient_c), "%d.%02d", amb_whole, amb_frac);
        human = mlx_is_human_detected() ? 1 : 0;
    }

    encoder_state_t enc = {0};
    cy_rslt_t enc_rslt = rotary_encoder_get_state(&enc);
    int enc_valid = (enc_rslt == CY_RSLT_SUCCESS) ? 1 : 0;

    rc522_uid_t uid = {0};
    rc522_status_t rfid_status = rc522_read_uid(&uid);
    const char *rfid = "na";
    char uid_hex[40] = "none";
    char sak_hex[8] = "na";

    if (rfid_status == RC522_STATUS_OK)
    {
        size_t used = 0;
        for (uint8_t i = 0; i < uid.uid_len && used + 3 < sizeof(uid_hex); i++)
        {
            used += (size_t)snprintf(uid_hex + used, sizeof(uid_hex) - used,
                                     (i == 0) ? "%02X" : ":%02X", uid.uid[i]);
        }
        snprintf(sak_hex, sizeof(sak_hex), "0x%02X", uid.sak);
        rfid = "uid";
    }
    else if (rfid_status == RC522_STATUS_NO_CARD || rfid_status == RC522_STATUS_TIMEOUT)
    {
        rfid = "none";
    }
    else if (rfid_status != RC522_STATUS_NOT_INITIALIZED)
    {
        rfid = "err";
    }

    snprintf(buf, len,
             "%s tick_ms=%lu "
             "[IMU] imu=%s "
             "[THERMAL] avg_c=%s ambient_c=%s human=%d "
             "[ENCODER] pos=%ld count=%lu dir=%s btn=%d "
             "[RFID] state=%s uid=%s sak=%s\r\n",
             prefix,
             (unsigned long)(xTaskGetTickCount() * portTICK_PERIOD_MS),
             orient,
             avg_c, ambient_c, human,
             (long)enc.position, (unsigned long)enc.pulse_count,
             enc_valid ? enc_dir_str(enc.direction) : "na",
             enc_valid ? (enc.button_pressed ? 1 : 0) : 0,
             rfid, uid_hex, sak_hex);
}

static void task_pi_stream(void *param)
{
    (void)param;

    char line[512];
    TickType_t last = xTaskGetTickCount();

    for (;;)
    {
        if (!s_pi_stream_all_enabled)
        {
            vTaskDelay(pdMS_TO_TICKS(50));
            last = xTaskGetTickCount();
            continue;
        }

        snapshot_snprint(line, sizeof(line), "EV all");
        Cy_SCB_UART_PutString(CONSOLE_SCB, line);

        uint32_t period_ms = s_pi_stream_all_period_ms;
        if (period_ms < 20) period_ms = 20;
        vTaskDelayUntil(&last, pdMS_TO_TICKS(period_ms));
    }
}

static BaseType_t ensure_stream_task(void)
{
    if (s_pi_stream_task != NULL)
    {
        return pdPASS;
    }

    return xTaskCreate(task_pi_stream,
                       "PiStream",
                       configMINIMAL_STACK_SIZE * 4,
                       NULL,
                       configMAX_PRIORITIES - 6,
                       &s_pi_stream_task);
}

static BaseType_t h_ping(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    snprintf(buf, len, "OK pong\r\n");
    return pdFALSE;
}

static BaseType_t h_id(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    char date_sanitized[16];
    snprintf(date_sanitized, sizeof(date_sanitized), "%s", __DATE__);
    for (size_t i = 0; date_sanitized[i] != '\0'; i++)
    {
        if (date_sanitized[i] == ' ')
        {
            date_sanitized[i] = '-';
        }
    }

    snprintf(buf, len, "OK board=stepper-integration fw=%s_%s\r\n",
             date_sanitized, __TIME__);
    return pdFALSE;
}

static BaseType_t h_all(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    snapshot_snprint(buf, len, "OK");
    return pdFALSE;
}

static BaseType_t h_imu_on(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    imu_message_type_t msg = IMU_ON;
    if (q_imu == NULL || xQueueSend(q_imu, &msg, 0) != pdPASS)
    {
        snprintf(buf, len, "ERR imu_queue_full\r\n");
    }
    else
    {
        snprintf(buf, len, "OK\r\n");
    }
    return pdFALSE;
}

static BaseType_t h_imu_off(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    imu_message_type_t msg = IMU_OFF;
    if (q_imu == NULL || xQueueSend(q_imu, &msg, 0) != pdPASS)
    {
        snprintf(buf, len, "ERR imu_queue_full\r\n");
    }
    else
    {
        snprintf(buf, len, "OK\r\n");
    }
    return pdFALSE;
}

static BaseType_t h_imu_read(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    int16_t ax = 0, ay = 0, az = 0, gx = 0, gy = 0, gz = 0;

    uint8_t status = imu_data_ready();
    if ((status & 0x03) == 0)
    {
        snprintf(buf, len, "ERR imu_not_ready status=0x%02X\r\n", status);
        return pdFALSE;
    }

    if (status & 0x01) imu_read_accel(&ax, &ay, &az);
    if (status & 0x02) imu_read_gyro(&gx, &gy, &gz);

    snprintf(buf, len,
             "OK ax=%d ay=%d az=%d gx=%d gy=%d gz=%d\r\n",
             ax, ay, az, gx, gy, gz);
    return pdFALSE;
}

static const char *enc_dir_str(encoder_direction_t d)
{
    switch (d)
    {
        case ENCODER_DIR_CLOCKWISE:         return "cw";
        case ENCODER_DIR_COUNTER_CLOCKWISE: return "ccw";
        case ENCODER_DIR_STOPPED:           /* fallthrough */
        default:                            return "stop";
    }
}

static BaseType_t h_enc(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    encoder_state_t s;
    cy_rslt_t r = rotary_encoder_get_state(&s);
    if (r != CY_RSLT_SUCCESS)
    {
        snprintf(buf, len, "ERR encoder_read_failed rslt=0x%08lX\r\n", (unsigned long)r);
        return pdFALSE;
    }

    snprintf(buf, len,
             "OK pos=%ld count=%lu dir=%s btn=%d\r\n",
             (long)s.position,
             (unsigned long)s.pulse_count,
             enc_dir_str(s.direction),
             s.button_pressed ? 1 : 0);
    return pdFALSE;
}

static BaseType_t h_enc_reset(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    cy_rslt_t r = rotary_encoder_reset_position();
    if (r != CY_RSLT_SUCCESS)
    {
        snprintf(buf, len, "ERR encoder_reset_failed rslt=0x%08lX\r\n", (unsigned long)r);
        return pdFALSE;
    }
    snprintf(buf, len, "OK\r\n");
    return pdFALSE;
}

static BaseType_t h_rfid(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    rc522_uid_t uid;
    rc522_status_t st = rc522_read_uid(&uid);

    if (st == RC522_STATUS_NOT_INITIALIZED)
    {
        /* Best-effort one-shot init; background task usually does this first. */
        if (rc522_init() != CY_RSLT_SUCCESS)
        {
            snprintf(buf, len, "ERR rfid_init_failed\r\n");
            return pdFALSE;
        }
        st = rc522_read_uid(&uid);
    }

    if (st == RC522_STATUS_OK)
    {
        char hex[40] = {0};
        size_t used = 0;
        for (uint8_t i = 0; i < uid.uid_len && used + 3 < sizeof(hex); i++)
        {
            used += (size_t)snprintf(hex + used, sizeof(hex) - used,
                                     (i == 0) ? "%02X" : ":%02X", uid.uid[i]);
        }
        snprintf(buf, len, "OK uid=%s sak=0x%02X\r\n", hex, uid.sak);
        return pdFALSE;
    }

    if (st == RC522_STATUS_NO_CARD || st == RC522_STATUS_TIMEOUT)
    {
        snprintf(buf, len, "OK none\r\n");
        return pdFALSE;
    }

    snprintf(buf, len, "ERR rfid_scan status=%d\r\n", (int)st);
    return pdFALSE;
}

static BaseType_t h_thermal(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    mlx_frame_t f;
    if (!mlx_get_latest_frame(&f) || !f.valid)
    {
        snprintf(buf, len, "OK valid=0 frames=%lu\r\n",
                 (unsigned long)f.frame_count);
        return pdFALSE;
    }

    float avg = mlx_frame_get_average_temp_C(&f);
    float ambient = (float)f.ta_centiC / 100.0f;

    int avg_whole = (int)avg;
    int avg_frac = (int)((avg - (float)avg_whole) * 100.0f);
    if (avg_frac < 0) avg_frac = -avg_frac;

    int amb_whole = (int)ambient;
    int amb_frac = (int)((ambient - (float)amb_whole) * 100.0f);
    if (amb_frac < 0) amb_frac = -amb_frac;

    snprintf(buf, len,
             "OK valid=1 avg_c=%d.%02d ambient_c=%d.%02d frames=%lu errs=%lu\r\n",
             avg_whole, avg_frac, amb_whole, amb_frac,
             (unsigned long)f.frame_count, (unsigned long)f.err_count);
    return pdFALSE;
}

static BaseType_t h_thermal_human(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    snprintf(buf, len, "OK human=%d\r\n", mlx_is_human_detected() ? 1 : 0);
    return pdFALSE;
}

static BaseType_t h_thermal_sample(char *buf, size_t len, const char *cmd)
{
    BaseType_t plen;
    const char *p = FreeRTOS_CLIGetParameter(cmd, 1, &plen);
    if (!p || plen <= 0)
    {
        snprintf(buf, len, "ERR bad_args\r\n");
        return pdFALSE;
    }

    if (plen == 1 && p[0] == '1')
    {
        mlx_enable_sampling(true);
        snprintf(buf, len, "OK enabled=1\r\n");
    }
    else if (plen == 1 && p[0] == '0')
    {
        mlx_enable_sampling(false);
        snprintf(buf, len, "OK enabled=0\r\n");
    }
    else
    {
        snprintf(buf, len, "ERR bad_args\r\n");
    }
    return pdFALSE;
}

/* Servo stub: the existing task_servo runs a 2-s GPIO toggle loop. We drive
 * the pin directly for the Pi; the task will overwrite it on its next tick.
 * When a real servo_set_position() lands, swap this handler to call it.
 */
static BaseType_t h_servo(char *buf, size_t len, const char *cmd)
{
    BaseType_t plen;
    const char *p = FreeRTOS_CLIGetParameter(cmd, 1, &plen);
    if (!p || plen != 1 || (p[0] != '0' && p[0] != '1'))
    {
        snprintf(buf, len, "ERR bad_args\r\n");
        return pdFALSE;
    }
    cyhal_gpio_write(SERVO_PIN, (p[0] == '1'));
    snprintf(buf, len, "OK pos=%c\r\n", p[0]);
    return pdFALSE;
}

#define PI_STREAM_ALL_DEFAULT_PERIOD_MS 200u

static BaseType_t h_stream_all(char *buf, size_t len, const char *cmd)
{
    BaseType_t plen;
    const char *p = FreeRTOS_CLIGetParameter(cmd, 1, &plen);
    if (!p || plen <= 0)
    {
        snprintf(buf, len, "ERR bad_args\r\n");
        return pdFALSE;
    }

    char tmp[16] = {0};
    snprintf(tmp, sizeof(tmp), "%.*s", (int)plen, p);

    if (strcmp(tmp, "stop") == 0)
    {
        s_pi_stream_all_enabled = false;
        snprintf(buf, len, "OK enabled=0\r\n");
        return pdFALSE;
    }

    uint32_t period_ms;
    if (strcmp(tmp, "start") == 0)
    {
        period_ms = PI_STREAM_ALL_DEFAULT_PERIOD_MS;
    }
    else
    {
        period_ms = (uint32_t)strtoul(tmp, NULL, 10);
        if (period_ms == 0)
        {
            s_pi_stream_all_enabled = false;
            snprintf(buf, len, "OK enabled=0\r\n");
            return pdFALSE;
        }
        if (period_ms < 20 || period_ms > 5000)
        {
            snprintf(buf, len, "ERR bad_args\r\n");
            return pdFALSE;
        }
    }

    if (ensure_stream_task() != pdPASS)
    {
        snprintf(buf, len, "ERR stream_task_create_failed\r\n");
        return pdFALSE;
    }

    s_pi_stream_all_period_ms = period_ms;
    s_pi_stream_all_enabled = true;
    snprintf(buf, len, "OK enabled=1 period_ms=%lu\r\n", (unsigned long)period_ms);
    return pdFALSE;
}

static const CLI_Command_Definition_t cmd_ping =
    { "pi_ping",            "\r\npi_ping:\r\n round-trip link test\r\n",
      h_ping,            0 };
static const CLI_Command_Definition_t cmd_id =
    { "pi_id",              "\r\npi_id:\r\n board id + firmware build stamp\r\n",
      h_id,              0 };
static const CLI_Command_Definition_t cmd_all =
    { "pi_all",             "\r\npi_all:\r\n one-shot combined sensor snapshot\r\n",
      h_all,             0 };
static const CLI_Command_Definition_t cmd_imu_on =
    { "pi_imu_on",          "\r\npi_imu_on: enable IMU sampling task\r\n",
      h_imu_on,          0 };
static const CLI_Command_Definition_t cmd_imu_off =
    { "pi_imu_off",         "\r\npi_imu_off: disable IMU sampling task\r\n",
      h_imu_off,         0 };
static const CLI_Command_Definition_t cmd_imu_read =
    { "pi_imu",             "\r\npi_imu: one-shot accel+gyro read\r\n",
      h_imu_read,        0 };
static const CLI_Command_Definition_t cmd_enc =
    { "pi_enc",             "\r\npi_enc: rotary encoder state\r\n",
      h_enc,             0 };
static const CLI_Command_Definition_t cmd_enc_reset =
    { "pi_enc_reset",       "\r\npi_enc_reset: zero the encoder position\r\n",
      h_enc_reset,       0 };
static const CLI_Command_Definition_t cmd_rfid =
    { "pi_rfid",            "\r\npi_rfid: one-shot RFID scan (UID or none)\r\n",
      h_rfid,            0 };
static const CLI_Command_Definition_t cmd_thermal =
    { "pi_thermal",         "\r\npi_thermal: thermal frame summary\r\n",
      h_thermal,         0 };
static const CLI_Command_Definition_t cmd_thermal_human =
    { "pi_thermal_human",   "\r\npi_thermal_human: human-detected flag\r\n",
      h_thermal_human,   0 };
static const CLI_Command_Definition_t cmd_thermal_sample =
    { "pi_thermal_sample",  "\r\npi_thermal_sample <0|1>: enable/disable sampling\r\n",
      h_thermal_sample,  1 };
static const CLI_Command_Definition_t cmd_servo =
    { "pi_servo",           "\r\npi_servo <0|1>: drive servo GPIO (stub)\r\n",
      h_servo,           1 };
static const CLI_Command_Definition_t cmd_stream_all =
    { "pi_stream_all",      "\r\npi_stream_all <start|stop|period_ms>:\r\n stream combined sensor packets\r\n start: default 200ms\r\n stop: pi_stream_all stop\r\n custom: pi_stream_all 500 (20-5000 ms)\r\n",
      h_stream_all,      1 };

void pi_cli_register_commands(void)
{
    FreeRTOS_CLIRegisterCommand(&cmd_ping);
    FreeRTOS_CLIRegisterCommand(&cmd_id);
    FreeRTOS_CLIRegisterCommand(&cmd_all);
    FreeRTOS_CLIRegisterCommand(&cmd_imu_on);
    FreeRTOS_CLIRegisterCommand(&cmd_imu_off);
    FreeRTOS_CLIRegisterCommand(&cmd_imu_read);
    FreeRTOS_CLIRegisterCommand(&cmd_enc);
    FreeRTOS_CLIRegisterCommand(&cmd_enc_reset);
    FreeRTOS_CLIRegisterCommand(&cmd_rfid);
    FreeRTOS_CLIRegisterCommand(&cmd_thermal);
    FreeRTOS_CLIRegisterCommand(&cmd_thermal_human);
    FreeRTOS_CLIRegisterCommand(&cmd_thermal_sample);
    FreeRTOS_CLIRegisterCommand(&cmd_servo);
    FreeRTOS_CLIRegisterCommand(&cmd_stream_all);
}
