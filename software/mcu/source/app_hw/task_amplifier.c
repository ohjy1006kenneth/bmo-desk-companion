#include "task_amplifier.h"
#include "cy_ctdac.h"
#include "timers.h"

/* ---------- configuration ---------- */
#define SINE_NUM_SAMPLES   32u
#define SINE_TIMER_CLK_HZ  1000000u
#define SINE_FREQ_HZ       440u
#define SINE_AMPLITUDE     2047   // full swing 0 V – 3.3 V
#define SINE_TIMER_PERIOD  ((SINE_TIMER_CLK_HZ / (SINE_FREQ_HZ * SINE_NUM_SAMPLES)) - 1u)

/* 32-sample normalized sine: -32767 to +32767 */
static const int16_t sine_lut[SINE_NUM_SAMPLES] = {
       0,   6393,  12539,  18204,  23170,  27245,  30273,  32137,
   32767,  32137,  30273,  27245,  23170,  18204,  12539,   6393,
       0,  -6393, -12539, -18204, -23170, -27245, -30273, -32137,
  -32767, -32137, -30273, -27245, -23170, -18204, -12539,  -6393
};

/* Precomputed signed 12-bit DAC samples — filled once at init */
static int16_t dac_samples[SINE_NUM_SAMPLES];

/* ---------- globals ---------- */
QueueHandle_t q_amplifier;

static cyhal_dac_t   dac_obj;
static cyhal_timer_t hw_timer;
static uint32_t      sample_idx  = 0;
static volatile bool sine_active = false;
static TimerHandle_t amp_beep_timer;

#define AMP_BEEP_DURATION_MS 500u

static void amp_beep_timer_cb(TimerHandle_t xTimer)
{
    (void)xTimer;
    sine_active = false;
    Cy_CTDAC_SetValue(CTDAC0, -2048);
}

/* ---------- hardware timer ISR ---------- */
static void hw_timer_isr(void *arg, cyhal_timer_event_t event)
{
    (void)arg; (void)event;
    if (!sine_active)
        return;
    Cy_CTDAC_SetValue(CTDAC0, (int32_t)dac_samples[sample_idx]);
    sample_idx = (sample_idx + 1) % SINE_NUM_SAMPLES;
}

/* ---------- forward declaration ---------- */
static BaseType_t cli_handler_amp(char *pcWriteBuffer, size_t xWriteBufferLen, const char *pcCommandString);

static const CLI_Command_Definition_t xAmp = {
    "amp", "\r\namp < on | off >\r\n", cli_handler_amp, 1
};

/* ---------- task ---------- */
static void task_amplifier(void *param)
{
    amp_message_type_t msg;
    (void)param;

    for (;;)
    {
        xQueueReceive(q_amplifier, &msg, portMAX_DELAY);

        if (msg == AMP_STOP)
        {
            (void)xTimerStop(amp_beep_timer, 0);
            sine_active = false;
            Cy_CTDAC_SetValue(CTDAC0, -2048);
        }
        else if (msg == AMP_START)
        {
            sample_idx  = 0;
            sine_active = true;
            (void)xTimerChangePeriod(amp_beep_timer, pdMS_TO_TICKS(AMP_BEEP_DURATION_MS), 0);
            (void)xTimerStart(amp_beep_timer, 0);
        }
    }
}

/* ---------- CLI handler ---------- */
static BaseType_t cli_handler_amp(char *pcWriteBuffer, size_t xWriteBufferLen, const char *pcCommandString)
{
    const char *pcParameter;
    BaseType_t xLen;
    amp_message_type_t amp_type;

    (void)xWriteBufferLen;
    configASSERT(pcWriteBuffer);
    pcParameter = FreeRTOS_CLIGetParameter(pcCommandString, 1, &xLen);
    configASSERT(pcParameter);

    memset(pcWriteBuffer, 0x00, xWriteBufferLen);
    strncat(pcWriteBuffer, pcParameter, xLen);

    if      (strcmp(pcWriteBuffer, "on")  == 0) amp_type = AMP_START;
    else if (strcmp(pcWriteBuffer, "off") == 0) amp_type = AMP_STOP;
    else { sprintf(pcWriteBuffer, "Error... invalid parameter\n\r"); return pdFALSE; }

    xQueueSendToBack(q_amplifier, &amp_type, portMAX_DELAY);
    memset(pcWriteBuffer, 0, xWriteBufferLen);
    return pdFALSE;
}

/* ---------- init ---------- */
void task_amplifier_init(void)
{
    /* Precompute signed 12-bit DAC values: 0 = VDDA/2, ±2047 = full range */
    for (uint32_t i = 0; i < SINE_NUM_SAMPLES; i++)
    {
        int32_t val = ((int32_t)sine_lut[i] * SINE_AMPLITUDE) / 32767;
        if (val >  2047) val =  2047;
        if (val < -2048) val = -2048;
        dac_samples[i] = (int16_t)val;
    }

    /* Init DAC */
    cyhal_dac_init(&dac_obj, MOD_1_PIN_DAC);
    Cy_CTDAC_SetValue(CTDAC0, -2048);  /* 0 V */

    q_amplifier = xQueueCreate(1, sizeof(amp_message_type_t));
    amp_beep_timer = xTimerCreate("AmpBeep", pdMS_TO_TICKS(AMP_BEEP_DURATION_MS), pdFALSE, NULL, amp_beep_timer_cb);
    FreeRTOS_CLIRegisterCommand(&xAmp);

    /* Hardware timer */
    const cyhal_timer_cfg_t timer_cfg = {
        .compare_value = 0,
        .period        = SINE_TIMER_PERIOD,
        .direction     = CYHAL_TIMER_DIR_UP,
        .is_compare    = false,
        .is_continuous = true,
        .value         = 0
    };
    cyhal_timer_init(&hw_timer, NC, NULL);
    cyhal_timer_set_frequency(&hw_timer, SINE_TIMER_CLK_HZ);
    cyhal_timer_configure(&hw_timer, &timer_cfg);
    cyhal_timer_register_callback(&hw_timer, hw_timer_isr, NULL);
    cyhal_timer_enable_event(&hw_timer, CYHAL_TIMER_IRQ_TERMINAL_COUNT, 0, true);
    cyhal_timer_start(&hw_timer);

    xTaskCreate(task_amplifier, "Task_Amplifier",
                configMINIMAL_STACK_SIZE * 2, NULL, configMAX_PRIORITIES - 3, NULL);
}
