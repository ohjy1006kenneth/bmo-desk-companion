#include "task_mlx90641_capture.h"

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "FreeRTOS_CLI.h"
#include "task_console.h"

#include "mlx90641_api_wrap.h"

#include "task_mlx90641_stream.h"
#include "cyhal_syspm.h"
#include "i2c.h"
#include "rotary_encoder.h"

static TaskHandle_t task_handle = NULL;
static SemaphoreHandle_t mutex_frame;

static mlx_frame_t g_latest;
static volatile bool g_run = false;
static volatile uint32_t g_period_ms = 1000;  // default 2 Hz task loop
static volatile uint8_t g_rr_code = 2;         // default 2 Hz sensor (rr=2)

static volatile bool g_mlx_i2c_inited = false; // lazy init flag for MODULE_SITE_2 I2C

static volatile bool g_watch_enabled = true;   // Always enabled for continuous monitoring
static volatile uint32_t g_watch_period_ms = 1000; /* default 1000 ms */
static TickType_t g_watch_last_eval_tick = 0;
static bool g_watch_has_eval = false;
static int g_watch_last_human_state = -1;  /* -1 = unknown, 0 = no human, 1 = human detected */
static volatile int g_last_read_rc = 0;
static volatile uint32_t g_read_fail_streak = 0;

static void task_mlx90641_capture(void *arg);

static void mlx_i2c_ensure_init(void)
{
    if (g_mlx_i2c_inited) return;
    
    /* Thermal sensor on MODULE_SITE_2 uses I2C pins P6_4/P6_5 (THER-AMP_SCL/SDA) */
    
    cy_rslt_t rslt = i2c_init(MODULE_SITE_2);
    if (rslt == CY_RSLT_SUCCESS)
    {
        g_mlx_i2c_inited = true;
        task_print_info("MLX I2C initialized on MODULE_SITE_2 (P6_4/P6_5)");
        
        /* Set sensor refresh rate now that I2C is ready */
        (void)mlx90641_api_set_refresh_rate(g_rr_code);
    }
    else
    {
        task_print_error("MLX I2C init failed on MODULE_SITE_1");
    }
}

/* ---------- CLI Commands ---------- */

static void mlx_apply_run(bool running)
{
    g_run = running;
    /* Prevent tickless deep sleep from stopping SCB/UART/I2C while capturing */
    if (running)
        (void)cyhal_syspm_lock_deepsleep();
    else
        (void)cyhal_syspm_unlock_deepsleep();
}

static int mlx_apply_sensor_refresh_rate_rr(uint8_t rr)
{
    int rc = mlx90641_api_set_refresh_rate(rr);
    if (rc == 0) g_rr_code = rr;
    return rc;
}

static bool mlx_apply_capture_period_ms(uint32_t ms)
{
    /* Reuse the old validation bounds */
    if (ms < 20 || ms > 5000) return false;
    g_period_ms = ms;
    return true;
}

static BaseType_t cli_mlxrun(char *buf, size_t len, const char *cmd)
{
    BaseType_t pLen;
    const char *p = FreeRTOS_CLIGetParameter(cmd, 1, &pLen);
    memset(buf, 0, len);

    if (!p)
    {
        snprintf(buf, len, "\r\nusage: mlxrun <start|stop>\r\n");
        return pdFALSE;
    }

    char sub[8] = {0};
    snprintf(sub, sizeof sub, "%.*s", (int)pLen, p);

    if (strcmp(sub, "start") == 0)
    {
        /* Just init I2C - mode switching is handled by demo_mode task */
        mlx_i2c_ensure_init();
        mlx_apply_run(true);
        snprintf(buf, len, "\r\nmlx: running\r\n");
    }
    else if (strcmp(sub, "stop") == 0)
    {
        mlx_apply_run(false);
        snprintf(buf, len, "\r\nmlx: stopped\r\n");
    }
    else
    {
        snprintf(buf, len, "\r\nusage: mlxrun <start|stop>\r\n");
    }

    return pdFALSE;
}

static BaseType_t cli_mlxfreq(char *buf, size_t len, const char *cmd)
{
    BaseType_t pLen;
    const char *p = FreeRTOS_CLIGetParameter(cmd, 1, &pLen);
    memset(buf, 0, len);

    if (!p)
    {
        snprintf(buf, len, "\r\nusage: mlxfreq <1|2|4|8|16>\r\n");
        return pdFALSE;
    }

    char tmp[8] = {0};
    snprintf(tmp, sizeof tmp, "%.*s", (int)pLen, p);
    uint32_t hz = (uint32_t)strtoul(tmp, NULL, 10);

    /* Fixed mapping: CLI Hz -> MLX refresh-rate enum + capture period. */
    static const struct
    {
        uint32_t hz;
        uint8_t rr;
        uint32_t period_ms;
    } s_map[] = {
        {1u,  1u, 2000u},
        {2u,  2u, 1000u},
        {4u,  3u, 500u},
        {8u,  4u, 250u},
        {16u, 5u, 125u},
    };

    uint8_t rr = 0;
    uint32_t period_ms = 0;
    bool found = false;
    for (size_t i = 0; i < sizeof s_map / sizeof s_map[0]; i++)
    {
        if (s_map[i].hz == hz)
        {
            rr = s_map[i].rr;
            period_ms = s_map[i].period_ms;
            found = true;
            break;
        }
    }

    if (!found)
    {
        snprintf(buf, len, "\r\nusage: mlxfreq <1|2|4|8|16>\r\n");
        return pdFALSE;
    }

    int rc = mlx_apply_sensor_refresh_rate_rr(rr);
    if (rc != 0)
    {
        snprintf(buf, len, "\r\nmlx: FAILED rc=%d\r\n", rc);
        return pdFALSE;
    }

    if (!mlx_apply_capture_period_ms(period_ms))
    {
        snprintf(buf, len, "\r\nmlx: FAILED to set period\r\n");
        return pdFALSE;
    }

    snprintf(buf, len, "\r\nmlx: freq=%lu Hz, period=%lu ms\r\n",
             (unsigned long)hz, (unsigned long)period_ms);
    return pdFALSE;
}

/* --- mlxgrid : print full 12x16 grid, one row per call --- */
typedef enum
{
    MLXGRID_MODE_RAW = 0,
    MLXGRID_MODE_BANDS = 1,
} mlxgrid_mode_t;

static bool          s_grid_active = false;
static uint8_t       s_grid_row = 0;
static mlx_frame_t   s_grid_frame;
static mlxgrid_mode_t s_grid_mode = MLXGRID_MODE_RAW;
static bool          s_grid_printed_legend = false;

static void append_centi(char **p, size_t *rem, int16_t c)
{
    int32_t v = c;
    const char *sign = "";
    if (v < 0) { sign = "-"; v = -v; }
    int whole = (int)(v / 100);
    int frac  = (int)(v % 100);

    int wrote = snprintf(*p, *rem, "%s%d.%02d ", sign, whole, frac);
    if (wrote < 0) return;
    if ((size_t)wrote >= *rem) { *rem = 0; return; }
    *p += wrote;
    *rem -= (size_t)wrote;
}

static inline char mlx_band_char_from_centiC(int16_t c)
{
    /* Thresholds:
       C for temp < 24.0 C
       A for 24.0 C <= temp < 30.0 C
       W for 30.0 C <= temp < 37.0 C
       H for temp >= 37.0 C */
    if (c < 2400) return 'C';
    if (c < 3000) return 'A';
    if (c < 3700) return 'W';
    return 'H';
}

static float mlx_frame_avg_C(const mlx_frame_t *f)
{
    int32_t sum = 0;
    for (int i = 0; i < MLX_PIXELS; i++)
        sum += f->pixels_centiC[i];
    return ((float)sum / (float)MLX_PIXELS) / 100.0f;
}

float mlx_frame_get_average_temp_C(const mlx_frame_t *frame)
{
    return mlx_frame_avg_C(frame);
}

static uint16_t mlx_frame_warm_cells_W_only(const mlx_frame_t *f)
{
    uint16_t n = 0;
    for (int i = 0; i < MLX_PIXELS; i++)
    {
        char b = mlx_band_char_from_centiC(f->pixels_centiC[i]);
        if (b == 'W') n++;
    }
    return n;
}

typedef struct
{
    uint8_t r;
    uint8_t c;
    uint8_t warm;
    uint8_t cold;
} mlx_face_win_t;

typedef struct
{
    float avgC;
    uint16_t warm_cells;
    bool chest_pass;
    bool face_pass;
    bool human_present;
    mlx_face_win_t best;
} mlx_human_result_t;

static mlx_human_result_t g_watch_last_result;

static void mlx_find_best_5x5_window(const mlx_frame_t *f, mlx_face_win_t *outBest, bool *outFaceHit)
{
    mlx_face_win_t best = {0, 0, 0, 25};
    bool hit = false;

    for (uint8_t r0 = 0; r0 + 5 <= MLX_H; r0++)
    {
        for (uint8_t c0 = 0; c0 + 5 <= MLX_W; c0++)
        {
            uint8_t warm = 0;
            uint8_t cold = 0;

            for (uint8_t r = 0; r < 5; r++)
            {
                int base = (int)(r0 + r) * MLX_W + (int)c0;
                for (uint8_t c = 0; c < 5; c++)
                {
                    char b = mlx_band_char_from_centiC(f->pixels_centiC[base + c]);
                    if (b == 'W') warm++;
                    else if (b == 'C') cold++;
                }
            }

            if (warm >= 20 && cold <= 1)
            {
                hit = true;
                best = (mlx_face_win_t){r0, c0, warm, cold};
                goto done;
            }

            if (warm > best.warm || (warm == best.warm && cold < best.cold))
            {
                best = (mlx_face_win_t){r0, c0, warm, cold};
            }
        }
    }

done:
    if (outBest) *outBest = best;
    if (outFaceHit) *outFaceHit = hit;
}

static void mlx_detect_human_from_frame(const mlx_frame_t *f, mlx_human_result_t *out)
{
    /* Simple detection: if warm cells > 30, human present */
    out->avgC = mlx_frame_avg_C(f);
    out->warm_cells = mlx_frame_warm_cells_W_only(f);

    out->human_present = (out->warm_cells > 30);
    out->chest_pass = false;
    out->face_pass = false;
    out->best = (mlx_face_win_t){0, 0, 0, 0};
}

static BaseType_t cli_mlxhuman(char *buf, size_t len, const char *cmd)
{
    BaseType_t pLen;
    const char *p = FreeRTOS_CLIGetParameter(cmd, 1, &pLen);
    memset(buf, 0, len);

    if (p)
    {
        snprintf(buf, len, "\r\nusage: mlxhuman\r\n");
        return pdFALSE;
    }

    mlx_frame_t f;
    if (!mlx_get_latest_frame(&f) || !f.valid)
    {
        snprintf(buf, len, "\r\nhuman: no frame yet (run mlxrun start)\r\n");
        return pdFALSE;
    }

    mlx_human_result_t res;
    mlx_detect_human_from_frame(&f, &res);

    if (res.chest_pass)
    {
        snprintf(buf, len, "\r\nhuman: YES (chest, avg=%.1fC, warm_cells=%u)\r\n",
                 (double)res.avgC, (unsigned)res.warm_cells);
        return pdFALSE;
    }

    if (res.face_pass)
    {
        snprintf(buf, len, "\r\nhuman: YES (face, win_r=%u, win_c=%u, warm=%u, cold=%u)\r\n",
                 (unsigned)res.best.r, (unsigned)res.best.c,
                 (unsigned)res.best.warm, (unsigned)res.best.cold);
        return pdFALSE;
    }

    snprintf(buf, len, "\r\nhuman: NO (avg=%.1fC, warm_cells=%u, best5x5 warm=%u, cold=%u)\r\n",
             (double)res.avgC, (unsigned)res.warm_cells,
             (unsigned)res.best.warm, (unsigned)res.best.cold);
    return pdFALSE;
}

static BaseType_t cli_mlxwatch(char *buf, size_t len, const char *cmd)
{
    BaseType_t pLen1, pLen2, pLen3;
    const char *p1 = FreeRTOS_CLIGetParameter(cmd, 1, &pLen1);
    const char *p2 = FreeRTOS_CLIGetParameter(cmd, 2, &pLen2);
    const char *p3 = FreeRTOS_CLIGetParameter(cmd, 3, &pLen3);

    memset(buf, 0, len);

    if (p3)
    {
        snprintf(buf, len, "\r\nusage: mlxwatch [start [period_ms]|stop]\r\n");
        return pdFALSE;
    }

    if (!p1)
    {
        /* Status print */
        bool enabled;
        uint32_t period_ms;
        bool has_eval;
        uint32_t frame_count;
        uint32_t err_count;
        int last_rc;
        mlx_human_result_t res;
        bool human_present;

        taskENTER_CRITICAL();
        enabled = g_watch_enabled;
        period_ms = g_watch_period_ms;
        has_eval = g_watch_has_eval;
        frame_count = g_latest.frame_count;
        err_count = g_latest.err_count;
        last_rc = g_last_read_rc;
        if (has_eval) res = g_watch_last_result;
        human_present = has_eval ? g_watch_last_result.human_present : false;
        taskEXIT_CRITICAL();

        if (!has_eval)
        {
            snprintf(buf, len, "\r\nwatch: %s period=%lums last=NO no eval yet frames=%lu errs=%lu last_rc=%d\r\n",
                     enabled ? "ON" : "OFF",
                     (unsigned long)period_ms,
                     (unsigned long)frame_count,
                     (unsigned long)err_count,
                     last_rc);
        }
        else
        {
            if (res.chest_pass)
            {
                snprintf(buf, len,
                         "\r\nwatch: %s period=%lums last=%s avg=%.1fC warm=%u chest\r\n",
                         enabled ? "ON" : "OFF",
                         (unsigned long)period_ms,
                         human_present ? "YES" : "NO",
                         (double)res.avgC,
                         (unsigned)res.warm_cells);
            }
            else if (res.face_pass)
            {
                snprintf(buf, len,
                         "\r\nwatch: %s period=%lums last=%s avg=%.1fC warm=%u face win_r=%u win_c=%u cold=%u\r\n",
                         enabled ? "ON" : "OFF",
                         (unsigned long)period_ms,
                         human_present ? "YES" : "NO",
                         (double)res.avgC,
                         (unsigned)res.warm_cells,
                         (unsigned)res.best.r,
                         (unsigned)res.best.c,
                         (unsigned)res.best.cold);
            }
            else
            {
                snprintf(buf, len,
                         "\r\nwatch: %s period=%lums last=%s avg=%.1fC warm=%u no-hit best5x5 warm=%u cold=%u\r\n",
                         enabled ? "ON" : "OFF",
                         (unsigned long)period_ms,
                         human_present ? "YES" : "NO",
                         (double)res.avgC,
                         (unsigned)res.warm_cells,
                         (unsigned)res.best.warm,
                         (unsigned)res.best.cold);
            }
        }

        return pdFALSE;
    }

    char sub1[16] = {0};
    snprintf(sub1, sizeof sub1, "%.*s", (int)pLen1, p1);

    if (strcmp(sub1, "stop") == 0)
    {
        if (p2)
        {
            snprintf(buf, len, "\r\nusage: mlxwatch [start [period_ms]|stop]\r\n");
            return pdFALSE;
        }

        taskENTER_CRITICAL();
        g_watch_enabled = false;
        taskEXIT_CRITICAL();

        snprintf(buf, len, "\r\nwatch: OFF\r\n");
        return pdFALSE;
    }

    if (strcmp(sub1, "start") == 0)
    {
        if (!p2)
        {
            taskENTER_CRITICAL();
            g_watch_enabled = true;
            g_watch_period_ms = 1000;
            taskEXIT_CRITICAL();

            snprintf(buf, len, "\r\nwatch: ON period=1000ms\r\n");
            return pdFALSE;
        }

        char tmp[16] = {0};
        snprintf(tmp, sizeof tmp, "%.*s", (int)pLen2, p2);
        uint32_t period_ms = (uint32_t)strtoul(tmp, NULL, 10);

        if (period_ms < 100 || period_ms > 10000)
        {
            snprintf(buf, len, "\r\nusage: mlxwatch [start [period_ms]|stop]\r\n");
            return pdFALSE;
        }

        taskENTER_CRITICAL();
        g_watch_enabled = true;
        g_watch_period_ms = period_ms;
        taskEXIT_CRITICAL();

        snprintf(buf, len, "\r\nwatch: ON period=%lums\r\n", (unsigned long)period_ms);
        return pdFALSE;
    }

    snprintf(buf, len, "\r\nusage: mlxwatch [start [period_ms]|stop]\r\n");
    return pdFALSE;
}

static BaseType_t cli_mlxgrid(char *buf, size_t len, const char *cmd)
{
    memset(buf, 0, len);

    /* First call: snapshot latest frame */
    if (!s_grid_active)
    {
        /* Parse optional mode: [raw|bands] */
        BaseType_t pLen, pLen2;
        const char *p = FreeRTOS_CLIGetParameter(cmd, 1, &pLen);
        const char *p2 = FreeRTOS_CLIGetParameter(cmd, 2, &pLen2);
        if (p2)
        {
            snprintf(buf, len, "\r\nusage: mlxgrid [raw|bands]\r\n");
            return pdFALSE;
        }

        s_grid_mode = MLXGRID_MODE_RAW;
        if (p)
        {
            char mode[8] = {0};
            snprintf(mode, sizeof mode, "%.*s", (int)pLen, p);
            if (strcmp(mode, "raw") == 0)
            {
                s_grid_mode = MLXGRID_MODE_RAW;
            }
            else if (strcmp(mode, "bands") == 0)
            {
                s_grid_mode = MLXGRID_MODE_BANDS;
            }
            else
            {
                snprintf(buf, len, "\r\nusage: mlxgrid [raw|bands]\r\n");
                return pdFALSE;
            }
        }

        mlx_frame_t f;
        if (!mlx_get_latest_frame(&f) || !f.valid)
        {
            snprintf(buf, len, "\r\nmlx: no frame yet (run mlxrun start)\r\n");
            return pdFALSE;
        }

        s_grid_frame = f;   /* snapshot so all rows are from one frame */
        s_grid_row = 0;
        s_grid_active = true;
        s_grid_printed_legend = false;
    }

    if (s_grid_row >= MLX_H)
    {
        s_grid_active = false;
        return pdFALSE;
    }

    const int base = (int)s_grid_row * MLX_W;

    char *w = buf;
    size_t rem = len;

    if (s_grid_mode == MLXGRID_MODE_BANDS && !s_grid_printed_legend)
    {
        int wrote = snprintf(w, rem, "\r\nlegend: C<24  A=24-30  W=30-37  H>=37\r\n");
        if (wrote <= 0 || (size_t)wrote >= rem)
        {
            /* If the buffer is too small, just continue with the row output. */
        }
        else
        {
            w += wrote;
            rem -= (size_t)wrote;
        }
        s_grid_printed_legend = true;
    }

    int wrote = snprintf(w, rem, "\r\nr%u: ", (unsigned)s_grid_row);
    if (wrote <= 0 || (size_t)wrote >= rem)
    {
        /* Can't print anything sensible. */
        s_grid_active = false;
        return pdFALSE;
    }
    w += wrote;
    rem -= (size_t)wrote;

    for (int col = 0; col < MLX_W; col++)
    {
        if (s_grid_mode == MLXGRID_MODE_RAW)
        {
            append_centi(&w, &rem, s_grid_frame.pixels_centiC[base + col]);
            if (rem == 0) break;
        }
        else
        {
            if (rem <= 2) { rem = 0; break; }
            char b = mlx_band_char_from_centiC(s_grid_frame.pixels_centiC[base + col]);
            int bw = snprintf(w, rem, "%c ", b);
            if (bw <= 0 || (size_t)bw >= rem) { rem = 0; break; }
            w += bw;
            rem -= (size_t)bw;
        }
    }

    if (rem > 2) snprintf(w, rem, "\r\n");

    s_grid_row++;

    if (s_grid_row < MLX_H)
    {
        return pdTRUE;   /* more rows to come */
    }
    else
    {
        s_grid_active = false;
        return pdFALSE;  /* done */
    }
}

static const CLI_Command_Definition_t cmd_mlxgrid   =
{
    "mlxgrid",
    "\r\nmlxgrid [raw|bands]: print latest thermal frame as numbers or temperature bands\r\n",
    cli_mlxgrid,
    -1
};
static const CLI_Command_Definition_t cmd_mlxhuman =
{
    "mlxhuman",
    "\r\nmlxhuman: analyze latest thermal frame for likely human presence\r\n",
    cli_mlxhuman,
    0
};
static const CLI_Command_Definition_t cmd_mlxwatch =
{
    "mlxwatch",
    "\r\nmlxwatch [start [period_ms]|stop]: enable/disable periodic human checks using latest captured frames\r\n",
    cli_mlxwatch,
    -1
};
static const CLI_Command_Definition_t cmd_mlxrun   =
{
    "mlxrun",
    "\r\nmlxrun <start|stop>: start/stop continuous capture\r\n",
    cli_mlxrun,
    1
};
static const CLI_Command_Definition_t cmd_mlxfreq  =
{
    "mlxfreq",
    "\r\nmlxfreq <1|2|4|8|16>: set sensor/capture frequency\r\n",
    cli_mlxfreq,
    1
};

/* ---------- Public API ---------- */

bool mlx_get_latest_frame(mlx_frame_t *out)
{
    if (!out || mutex_frame == NULL) return false;

    /* Never block forever: if the capture task wedges while holding the mutex,
       streaming should continue (keepalives) instead of going totally silent. */
    if (xSemaphoreTake(mutex_frame, pdMS_TO_TICKS(20)) != pdTRUE)
    {
        return false;
    }
    *out = g_latest;
    xSemaphoreGive(mutex_frame);

    return true;
}

static BaseType_t cli_mlxstream(char *buf, size_t len, const char *cmd)
{
    memset(buf, 0, len);

    BaseType_t pLen1, pLen2, pLen3;
    const char *p1 = FreeRTOS_CLIGetParameter(cmd, 1, &pLen1);
    const char *p2 = FreeRTOS_CLIGetParameter(cmd, 2, &pLen2);
    const char *p3 = FreeRTOS_CLIGetParameter(cmd, 3, &pLen3);

    if (!p1)
    {
        snprintf(buf, len, "\r\nUsage: mlxstream start <baud> [fps]\r\n");
        return pdFALSE;
    }

    char sub[16] = {0};
    snprintf(sub, sizeof sub, "%.*s", (int)pLen1, p1);

    if (strcmp(sub, "start") != 0)
    {
        snprintf(buf, len, "\r\nUsage: mlxstream start <baud> [fps]\r\n");
        return pdFALSE;
    }

    if (!p2)
    {
        snprintf(buf, len, "\r\nUsage: mlxstream start <baud> [fps]\r\n");
        return pdFALSE;
    }

    char bbuf[16] = {0};
    snprintf(bbuf, sizeof bbuf, "%.*s", (int)pLen2, p2);
    uint32_t baud = (uint32_t)strtoul(bbuf, NULL, 10);

    uint32_t fps = 8;
    if (p3)
    {
        char fbuf[8] = {0};
        snprintf(fbuf, sizeof fbuf, "%.*s", (int)pLen3, p3);
        fps = (uint32_t)strtoul(fbuf, NULL, 10);
        if (fps < 1) fps = 1;
        if (fps > 32) fps = 32;
    }

    mlxstream_start(baud, fps);

    /* We already printed OK STREAM using task_print before switching baud.
       Keep CLI output short. */
    snprintf(buf, len, "\r\nSwitching to stream...\r\n");
    return pdFALSE;
}

static const CLI_Command_Definition_t cmd_mlxstream =
{
    "mlxstream",
    "\r\nmlxstream start <baud> [fps]\r\n",
    cli_mlxstream,
    -1
};

void task_mlx90641_capture_init(void)
{
    mutex_frame = xSemaphoreCreateMutex();
    memset(&g_latest, 0, sizeof(g_latest));

    /* Don't set refresh rate at boot - will be set by lazy init when sensor is actually used */
    /* (void)mlx90641_api_set_refresh_rate(g_rr_code); */

    /* Register CLI commands */
    FreeRTOS_CLIRegisterCommand(&cmd_mlxrun);
    FreeRTOS_CLIRegisterCommand(&cmd_mlxfreq);

    FreeRTOS_CLIRegisterCommand(&cmd_mlxgrid);
    FreeRTOS_CLIRegisterCommand(&cmd_mlxhuman);
    FreeRTOS_CLIRegisterCommand(&cmd_mlxwatch);

    xTaskCreate(task_mlx90641_capture,
                "Task_MLX",
                configMINIMAL_STACK_SIZE * 10,
                NULL,
                configMAX_PRIORITIES - 6,
                &task_handle);

    task_print_info("MLX task ready: mlxrun/mlxfreq/mlxgrid/mlxhuman/mlxwatch/mlxstream (default 2Hz/1000ms)");
    FreeRTOS_CLIRegisterCommand(&cmd_mlxstream);

    task_mlx90641_stream_init();
    task_print_info("MLX stream task init");
}

/* --- Exported API for Demo Mode --- */

void mlx_enable_sampling(bool enable)
{
    g_run = enable;
    if (enable)
        (void)cyhal_syspm_lock_deepsleep();
    else
        (void)cyhal_syspm_unlock_deepsleep();
    task_print_info(enable ? "Thermal sampling enabled" : "Thermal sampling disabled");
}

void mlx_enable_watch_mode(bool enable)
{
    if (enable)
    {
        mlx_i2c_ensure_init();
        g_run = true;
        g_watch_enabled = true;
        task_print_info("Thermal watch mode enabled - monitoring for human presence");
    }
    else
    {
        g_watch_enabled = false;
        g_run = false;
        task_print_info("Thermal watch mode disabled");
    }
}

bool mlx_is_human_detected(void)
{
    mlx_frame_t f;
    if (!mlx_get_latest_frame(&f) || !f.valid)
        return false;

    mlx_human_result_t res = {0};
    mlx_detect_human_from_frame(&f, &res);
    return res.human_present;
}

void mlx_init_thermal_monitor(void)
{
    /* Auto-start thermal camera monitoring on boot */
    mlx_enable_sampling(true);
    mlx_enable_watch_mode(true);
}

bool mlx_get_human_debug(mlx_human_debug_t *out)
{
    if (!out)
    {
        return false;
    }

    memset(out, 0, sizeof(*out));

    mlx_frame_t f;
    if (!mlx_get_latest_frame(&f) || !f.valid)
    {
        out->valid_frame = false;
        return false;
    }

    mlx_human_result_t res = {0};
    mlx_detect_human_from_frame(&f, &res);

    out->valid_frame = true;
    out->human_present = res.human_present;
    out->chest_pass = res.chest_pass;
    out->face_pass = res.face_pass;
    out->avgC = res.avgC;
    out->warm_cells = res.warm_cells;
    out->best_r = res.best.r;
    out->best_c = res.best.c;
    out->best_warm = res.best.warm;
    out->best_cold = res.best.cold;

    return true;
}

/* ---------- Task ---------- */

static void task_mlx90641_capture(void *arg)
{
    (void)arg;

    TickType_t last = xTaskGetTickCount();

    for (;;)
    {
        if (g_run)
        {
            mlx_i2c_ensure_init();  /* Lazy init I2C if not already done */
            
            int16_t temps[MLX_PIXELS];
            int16_t ta = 0;
            uint8_t sp = 0;

            int rc = mlx90641_api_read_temps_centiC(temps, &ta, &sp);
            if (rc == 0)
            {
                g_last_read_rc = 0;
                g_read_fail_streak = 0;

                xSemaphoreTake(mutex_frame, portMAX_DELAY);
                g_latest.frame_count++;
                g_latest.ta_centiC = ta;
                g_latest.subpage = sp;
                g_latest.valid = true;
                for (int i = 0; i < MLX_PIXELS; i++) g_latest.pixels_centiC[i] = temps[i];

                /* Snapshot so we can run human monitoring inline without
                 * extending the mutex critical section. */
                mlx_frame_t frame_snapshot = g_latest;
                xSemaphoreGive(mutex_frame);

                /* Periodic human monitoring (inline, no extra tasks/queues). */
                bool enabled;
                uint32_t period_ms;
                TickType_t last_tick;
                bool has_eval;

                taskENTER_CRITICAL();
                enabled = g_watch_enabled;
                period_ms = g_watch_period_ms;
                last_tick = g_watch_last_eval_tick;
                has_eval = g_watch_has_eval;
                taskEXIT_CRITICAL();

                if (enabled)
                {
                    /* Evaluate on every frame for continuous detection */
                    mlx_human_result_t res;
                    mlx_detect_human_from_frame(&frame_snapshot, &res);

                    int curr_state = res.human_present ? 1 : 0;
                    
                    taskENTER_CRITICAL();
                    g_watch_last_result = res;
                    g_watch_has_eval = true;
                    
                    /* Only print/alert on state transition */
                    if (curr_state != g_watch_last_human_state && g_watch_last_human_state != -1)
                    {
                        if (curr_state == 1)
                        {
                            task_print("human recognized\r\n");
                        }
                        else
                        {
                            task_print("no human\r\n");
                        }
                    }
                    g_watch_last_human_state = curr_state;
                    taskEXIT_CRITICAL();
                }
            }
            else
            {
                g_last_read_rc = rc;
                g_read_fail_streak++;

                xSemaphoreTake(mutex_frame, portMAX_DELAY);
                g_latest.err_count++;
                xSemaphoreGive(mutex_frame);

                if ((g_read_fail_streak == 1u) || ((g_read_fail_streak % 10u) == 0u))
                {
                    task_print_warning("MLX read failed rc=%d streak=%lu\r\n",
                                       rc,
                                       (unsigned long)g_read_fail_streak);
                }
            }
        }

        vTaskDelayUntil(&last, pdMS_TO_TICKS(g_period_ms));
    }
}
