#include "task_rc522.h"

#include "rc522.h"
#include "task_console.h"

#include <string.h>
#include <stdio.h>

#define RC522_POLL_PERIOD_MIN_MS  (50u)
#define RC522_POLL_PERIOD_MAX_MS  (5000u)
#define RC522_POLL_PERIOD_DEF_MS  (250u)

/* Hat type enum */
typedef enum {
    HAT_TYPE_UNKNOWN = 0,
    HAT_TYPE_COWBOY,
    HAT_TYPE_WIZARD,
    HAT_TYPE_GRAD,
    HAT_TYPE_CROWN
} hat_type_t;

/* UID to hat mapping structure */
typedef struct {
    uint8_t uid[10];
    uint8_t uid_len;
    hat_type_t hat_type;
    const char *hat_name;
} uid_to_hat_t;

/* Hat mapping table */
static const uid_to_hat_t s_uid_hat_map[] = {
    { {0x04, 0x97, 0x57, 0x14, 0x6F, 0x61, 0x80}, 7, HAT_TYPE_COWBOY, "Cowboy Hat" },
    { {0x04, 0xA6, 0x68, 0x13, 0x6F, 0x61, 0x80}, 7, HAT_TYPE_WIZARD, "Wizard Hat" },
    { {0x04, 0x6A, 0x80, 0x24, 0x5F, 0x61, 0x80}, 7, HAT_TYPE_GRAD, "Grad Hat" },
    { {0x04, 0x9D, 0xB8, 0x24, 0x5F, 0x61, 0x80}, 7, HAT_TYPE_CROWN, "Crown" }
};

#define NUM_HAT_MAPPINGS (sizeof(s_uid_hat_map) / sizeof(s_uid_hat_map[0]))

static TaskHandle_t s_task_handle = NULL;

static volatile bool s_poll_enabled = true;
static volatile uint32_t s_poll_period_ms = 500u;
static volatile bool s_rc522_init_ok = false;
static volatile bool s_rc522_hw_attempted = false;

static bool s_last_uid_valid = false;
static uint8_t s_last_uid[10];
static uint8_t s_last_uid_len = 0u;

static void task_rc522_poll(void *param);
static BaseType_t cli_rc522_scan(char *buf, size_t len, const char *cmd);
static BaseType_t cli_rc522_poll(char *buf, size_t len, const char *cmd);
static BaseType_t cli_rc522_status(char *buf, size_t len, const char *cmd);
static BaseType_t cli_rc522_probe(char *buf, size_t len, const char *cmd);
static BaseType_t cli_rc522_trace(char *buf, size_t len, const char *cmd);

/* SPI must complete via ISR; call only after scheduler is running (task or CLI context). */
static void rc522_hw_try_init(void)
{
    if (s_rc522_hw_attempted)
    {
        return;
    }
    s_rc522_hw_attempted = true;

    cy_rslt_t rslt = rc522_init();
    s_rc522_init_ok = (rslt == CY_RSLT_SUCCESS);

    if (s_rc522_init_ok)
    {
        task_print_info("RC522 hardware ready");
    }
    else
    {
        task_print_error("RC522 hardware init failed");
    }
}

static void rc522_uid_to_hex(const rc522_uid_t *uid, char *out, size_t out_len)
{
    size_t used = 0u;
    if ((uid == NULL) || (out == NULL) || (out_len == 0u))
    {
        return;
    }

    out[0] = '\0';
    for (uint8_t i = 0u; i < uid->uid_len; i++)
    {
        int wrote = snprintf(out + used, out_len - used, (i == 0u) ? "%02X" : ":%02X", uid->uid[i]);
        if ((wrote <= 0) || ((size_t)wrote >= (out_len - used)))
        {
            break;
        }
        used += (size_t)wrote;
    }
}

static bool rc522_uid_matches_last(const rc522_uid_t *uid)
{
    if ((uid == NULL) || !s_last_uid_valid)
    {
        return false;
    }

    if (uid->uid_len != s_last_uid_len)
    {
        return false;
    }

    return (memcmp(uid->uid, s_last_uid, uid->uid_len) == 0);
}

static void rc522_uid_update_last(const rc522_uid_t *uid)
{
    if (uid == NULL)
    {
        return;
    }

    memset(s_last_uid, 0, sizeof(s_last_uid));
    memcpy(s_last_uid, uid->uid, uid->uid_len);
    s_last_uid_len = uid->uid_len;
    s_last_uid_valid = true;
}

static void rc522_uid_clear_last(void)
{
    memset(s_last_uid, 0, sizeof(s_last_uid));
    s_last_uid_len = 0u;
    s_last_uid_valid = false;
}

static const char *rc522_uid_to_hat_name(const rc522_uid_t *uid)
{
    if (uid == NULL)
    {
        return "Unknown";
    }

    for (size_t i = 0; i < NUM_HAT_MAPPINGS; i++)
    {
        if ((uid->uid_len == s_uid_hat_map[i].uid_len) &&
            (memcmp(uid->uid, s_uid_hat_map[i].uid, uid->uid_len) == 0))
        {
            return s_uid_hat_map[i].hat_name;
        }
    }

    return "Unknown Hat";
}

static BaseType_t cli_rc522_scan(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    memset(buf, 0, len);

    rc522_hw_try_init();

    if (!s_rc522_init_ok)
    {
        snprintf(buf, len, "\r\nrc522: init failed/unavailable\r\n");
        return pdFALSE;
    }

    rc522_uid_t uid;
    rc522_status_t st = rc522_read_uid(&uid);
    if (st == RC522_STATUS_OK)
    {
        char uid_hex[40];
        rc522_uid_to_hex(&uid, uid_hex, sizeof(uid_hex));
        const char *hat_name = rc522_uid_to_hat_name(&uid);
        snprintf(buf, len, "\r\nrc522: card detected UID=%s → %s\r\n", uid_hex, hat_name);
        return pdFALSE;
    }

    if ((st == RC522_STATUS_NO_CARD) || (st == RC522_STATUS_TIMEOUT))
    {
        snprintf(buf, len, "\r\nrc522: no card detected\r\n");
        return pdFALSE;
    }

    snprintf(buf, len, "\r\nrc522: scan error (%d)\r\n", (int)st);
    return pdFALSE;
}

static BaseType_t cli_rc522_poll(char *buf, size_t len, const char *cmd)
{
    memset(buf, 0, len);

    BaseType_t pLen1, pLen2;
    const char *p1 = FreeRTOS_CLIGetParameter(cmd, 1, &pLen1);
    const char *p2 = FreeRTOS_CLIGetParameter(cmd, 2, &pLen2);

    if (!p1)
    {
        snprintf(buf, len, "\r\nUsage: rc522poll start [ms]|stop\r\n");
        return pdFALSE;
    }

    char sub[16] = {0};
    snprintf(sub, sizeof sub, "%.*s", (int)pLen1, p1);

    if (strcmp(sub, "start") == 0)
    {
        rc522_hw_try_init();

        if (!s_rc522_init_ok)
        {
            snprintf(buf, len, "\r\nrc522: init failed/unavailable\r\n");
            return pdFALSE;
        }

        if (p2)
        {
            char tmp[16] = {0};
            snprintf(tmp, sizeof tmp, "%.*s", (int)pLen2, p2);
            uint32_t ms = (uint32_t)strtoul(tmp, NULL, 10);

            if ((ms < RC522_POLL_PERIOD_MIN_MS) || (ms > RC522_POLL_PERIOD_MAX_MS))
            {
                snprintf(buf, len, "\r\nrc522poll: range %lu..%lu ms\r\n",
                         (unsigned long)RC522_POLL_PERIOD_MIN_MS,
                         (unsigned long)RC522_POLL_PERIOD_MAX_MS);
                return pdFALSE;
            }
            s_poll_period_ms = ms;
        }

        s_poll_enabled = true;
        rc522_uid_clear_last();
        snprintf(buf, len, "\r\nrc522poll: started (%lu ms)\r\n", (unsigned long)s_poll_period_ms);
        return pdFALSE;
    }
    else if (strcmp(sub, "stop") == 0)
    {
        s_poll_enabled = false;
        rc522_uid_clear_last();
        snprintf(buf, len, "\r\nrc522poll: stopped\r\n");
        return pdFALSE;
    }

    snprintf(buf, len, "\r\nUsage: rc522poll start [ms]|stop\r\n");
    return pdFALSE;
}

static BaseType_t cli_rc522_status(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    memset(buf, 0, len);

    const char *init_str = "pending";
    if (s_rc522_hw_attempted)
    {
        init_str = s_rc522_init_ok ? "ok" : "failed";
    }

    snprintf(buf, len,
             "\r\nrc522 status:\r\n"
             "  init: %s\r\n"
             "  polling: %s\r\n"
             "  period_ms: %lu\r\n",
             init_str,
             s_poll_enabled ? "on" : "off",
             (unsigned long)s_poll_period_ms);

    return pdFALSE;
}

static BaseType_t cli_rc522_probe(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    memset(buf, 0, len);

    rc522_hw_try_init();

    if (!s_rc522_init_ok)
    {
        snprintf(buf, len, "\r\nrc522: init failed — probe skipped (check SPI / P9.0–P9.3)\r\n");
        return pdFALSE;
    }

    rc522_probe_snprint(buf, len);
    return pdFALSE;
}

static BaseType_t cli_rc522_trace(char *buf, size_t len, const char *cmd)
{
    (void)cmd;
    memset(buf, 0, len);

    rc522_hw_try_init();

    if (!s_rc522_init_ok)
    {
        snprintf(buf, len, "\r\nrc522: init failed — trace skipped\r\n");
        return pdFALSE;
    }

    rc522_trace_snprint(buf, len);
    return pdFALSE;
}

static const CLI_Command_Definition_t cmd_rc522scan =
{
    "rc522scan",
    "\r\nrc522scan: one-shot card scan, print UID if found\r\n",
    cli_rc522_scan,
    0
};

static const CLI_Command_Definition_t cmd_rc522poll =
{
    "rc522poll",
    "\r\nrc522poll start [ms]|stop: periodic scan and print NEW UIDs\r\n",
    cli_rc522_poll,
    -1
};

static const CLI_Command_Definition_t cmd_rc522status =
{
    "rc522status",
    "\r\nrc522status: show RC522 init/poll status\r\n",
    cli_rc522_status,
    0
};

static const CLI_Command_Definition_t cmd_rc522probe =
{
    "rc522probe",
    "\r\nrc522probe: VersionReg + RF registers (verify SPI / MFRC522)\r\n",
    cli_rc522_probe,
    0
};

static const CLI_Command_Definition_t cmd_rc522trace =
{
    "rc522trace",
    "\r\nrc522trace: REQA/WUPA + anticollision + select (irq/err/fifo)\r\n",
    cli_rc522_trace,
    0
};

static void task_rc522_poll(void *param)
{
    (void)param;
    TickType_t last = xTaskGetTickCount();

    for (;;)
    {
        rc522_hw_try_init();

        if (s_poll_enabled && s_rc522_init_ok)
        {
            rc522_uid_t uid;
            rc522_status_t st = rc522_read_uid(&uid);

            if (st == RC522_STATUS_OK)
            {
                char uid_hex[40];
                rc522_uid_to_hex(&uid, uid_hex, sizeof(uid_hex));
                const char *hat_name = rc522_uid_to_hat_name(&uid);
                task_print("\r\nrc522: card detected UID=%s → %s\r\n", uid_hex, hat_name);
            }
            else if ((st == RC522_STATUS_NO_CARD) || (st == RC522_STATUS_TIMEOUT))
            {
                rc522_uid_clear_last();
            }
        }

        vTaskDelayUntil(&last, pdMS_TO_TICKS(s_poll_period_ms));
    }
}

void task_rc522_init(void)
{
    s_rc522_init_ok = false;
    s_rc522_hw_attempted = false;

    FreeRTOS_CLIRegisterCommand(&cmd_rc522scan);
    FreeRTOS_CLIRegisterCommand(&cmd_rc522poll);
    FreeRTOS_CLIRegisterCommand(&cmd_rc522status);
    FreeRTOS_CLIRegisterCommand(&cmd_rc522probe);
    FreeRTOS_CLIRegisterCommand(&cmd_rc522trace);

    xTaskCreate(task_rc522_poll,
                "Task_RC522",
                configMINIMAL_STACK_SIZE * 4,
                NULL,
                configMAX_PRIORITIES - 7,
                &s_task_handle);

    task_print_info("RC522 CLI registered (hardware init after scheduler)");
}
