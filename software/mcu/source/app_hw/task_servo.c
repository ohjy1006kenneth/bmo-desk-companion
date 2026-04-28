#include "task_servo.h"
#include "task_console.h"

#include <string.h>

#define SERVO_PWM_FREQ_HZ    (50.0f)

#if (SERVO_ENABLE_RIGHT)
#define SERVO_RIGHT_PRESENT   (true)
#else
#define SERVO_RIGHT_PRESENT   (false)
#endif

typedef struct
{
    cyhal_pwm_t pwm;
    bool enabled;
    bool initialized;
    bool inverted;
    uint16_t angle_deg;
    uint16_t pulse_min_us;
    uint16_t pulse_center_us;
    uint16_t pulse_max_us;
} servo_channel_t;

static servo_channel_t s_left =
{
    .enabled = true,
    .initialized = false,
    .inverted = false,
    .angle_deg = 90u,
    .pulse_min_us = SERVO_MIN_PULSE_US,
    .pulse_center_us = SERVO_CENTER_PULSE_US,
    .pulse_max_us = SERVO_MAX_PULSE_US
};

static servo_channel_t s_right =
{
    .enabled = SERVO_RIGHT_PRESENT,
    .initialized = false,
    .inverted = false,
    .angle_deg = 90u,
    .pulse_min_us = SERVO_MIN_PULSE_US,
    .pulse_center_us = SERVO_CENTER_PULSE_US,
    .pulse_max_us = SERVO_MAX_PULSE_US
};

static bool s_servo_initialized = false;

static uint16_t servo_clamp_angle(uint16_t angle_deg)
{
    if (angle_deg > SERVO_MAX_ANGLE_DEG)
    {
        return SERVO_MAX_ANGLE_DEG;
    }
    return angle_deg;
}

static uint16_t servo_angle_to_pulse_us(const servo_channel_t *ch, uint16_t angle_deg)
{
    uint16_t clamped = servo_clamp_angle(angle_deg);
    uint32_t mapped = (uint32_t)ch->pulse_min_us +
                      ((uint32_t)(ch->pulse_max_us - ch->pulse_min_us) * clamped) / SERVO_MAX_ANGLE_DEG;
    return (uint16_t)mapped;
}

static uint16_t servo_get_channel_pulse_us(const servo_channel_t *ch)
{
    return servo_angle_to_pulse_us(ch, ch->angle_deg);
}

static cy_rslt_t servo_apply_channel(servo_channel_t *ch, uint16_t angle_deg)
{
    if (!ch->enabled)
    {
        return CY_RSLT_SUCCESS;
    }

    if (!ch->initialized)
    {
        return CY_RSLT_SUCCESS;
    }

    uint16_t clamped = servo_clamp_angle(angle_deg);
    uint16_t applied = clamped;

    if (ch->inverted)
    {
        applied = (uint16_t)(SERVO_MAX_ANGLE_DEG - clamped);
    }

    uint16_t pulse_us = servo_angle_to_pulse_us(ch, applied);
    float duty_cycle = (100.0f * (float)pulse_us) / (float)SERVO_PERIOD_US;

    cy_rslt_t rslt = cyhal_pwm_set_duty_cycle(&ch->pwm, duty_cycle, SERVO_PWM_FREQ_HZ);
    if (rslt == CY_RSLT_SUCCESS)
    {
        ch->angle_deg = clamped;
    }

    return rslt;
}

static cy_rslt_t servo_channel_init(servo_channel_t *ch, cyhal_gpio_t pin)
{
    if (!ch->enabled)
    {
        return CY_RSLT_SUCCESS;
    }

    cy_rslt_t rslt = cyhal_pwm_init(&ch->pwm, pin, NULL);
    if (rslt != CY_RSLT_SUCCESS)
    {
        return rslt;
    }

    ch->initialized = true;

    rslt = servo_apply_channel(ch, ch->angle_deg);
    if (rslt != CY_RSLT_SUCCESS)
    {
        return rslt;
    }

    return cyhal_pwm_start(&ch->pwm);
}

cy_rslt_t servo_set_left_angle(uint16_t angle_deg)
{
    return servo_apply_channel(&s_left, angle_deg);
}

cy_rslt_t servo_set_right_angle(uint16_t angle_deg)
{
    if (!s_right.enabled)
    {
        return CY_RSLT_SUCCESS;
    }
    return servo_apply_channel(&s_right, angle_deg);
}

cy_rslt_t servo_set_both_angles(uint16_t left_angle_deg, uint16_t right_angle_deg)
{
    cy_rslt_t rslt_left = servo_set_left_angle(left_angle_deg);
    cy_rslt_t rslt_right = servo_set_right_angle(right_angle_deg);
    return (rslt_left != CY_RSLT_SUCCESS) ? rslt_left : rslt_right;
}

cy_rslt_t servo_center(void)
{
    return servo_set_both_angles(90u, 90u);
}

void servo_get_status(servo_status_t *status)
{
    if (status == NULL)
    {
        return;
    }

    status->initialized = s_servo_initialized;
    status->left_enabled = s_left.enabled;
    status->right_enabled = s_right.enabled;
    status->left_angle_deg = s_left.angle_deg;
    status->right_angle_deg = s_right.angle_deg;
    status->left_pulse_us = servo_get_channel_pulse_us(&s_left);
    status->right_pulse_us = s_right.enabled ? servo_get_channel_pulse_us(&s_right) : 0u;
}

static BaseType_t cli_handler_servo(
    char *pcWriteBuffer,
    size_t xWriteBufferLen,
    const char *pcCommandString)
{
    BaseType_t p1_len;
    const char *p1 = FreeRTOS_CLIGetParameter(pcCommandString, 1, &p1_len);
    char sub_cmd[16] = {0};

    memset(pcWriteBuffer, 0, xWriteBufferLen);

    if (!s_servo_initialized)
    {
        snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: not initialized\r\n");
        return pdFALSE;
    }

    if (p1 == NULL)
    {
        snprintf(pcWriteBuffer, xWriteBufferLen,
                 "\r\nUsage:\r\n"
                 "  servo l <deg>\r\n"
                 "  servo r <deg>\r\n"
                 "  servo b <left_deg> <right_deg>\r\n"
                 "  servo center\r\n"
                 "  servo status\r\n");
        return pdFALSE;
    }

    snprintf(sub_cmd, sizeof(sub_cmd), "%.*s", (int)p1_len, p1);

    if (strcmp(sub_cmd, "center") == 0)
    {
        cy_rslt_t rslt = servo_center();
        if (rslt == CY_RSLT_SUCCESS)
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: centered\r\n");
        }
        else
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: center failed (0x%08lx)\r\n", (unsigned long)rslt);
        }
        return pdFALSE;
    }

    if (strcmp(sub_cmd, "status") == 0)
    {
        servo_status_t status = {0};
        servo_get_status(&status);
        snprintf(pcWriteBuffer, xWriteBufferLen,
                 "\r\nservo status:\r\n"
                 "  init: %s\r\n"
                 "  left: %s, angle=%u deg, pulse=%u us\r\n"
                 "  right: %s, angle=%u deg, pulse=%u us\r\n",
                 status.initialized ? "ok" : "not-init",
                 status.left_enabled ? "enabled" : "disabled",
                 (unsigned int)status.left_angle_deg,
                 (unsigned int)status.left_pulse_us,
                 status.right_enabled ? "enabled" : "disabled",
                 (unsigned int)status.right_angle_deg,
                 (unsigned int)status.right_pulse_us);
        return pdFALSE;
    }

    if (strcmp(sub_cmd, "l") == 0)
    {
        BaseType_t p2_len;
        const char *p2 = FreeRTOS_CLIGetParameter(pcCommandString, 2, &p2_len);
        char deg_str[16] = {0};
        uint16_t deg;
        cy_rslt_t rslt;

        if (p2 == NULL)
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nUsage: servo l <deg>\r\n");
            return pdFALSE;
        }

        snprintf(deg_str, sizeof(deg_str), "%.*s", (int)p2_len, p2);
        deg = (uint16_t)strtoul(deg_str, NULL, 10);

        rslt = servo_set_left_angle(deg);
        if (rslt == CY_RSLT_SUCCESS)
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: left=%u deg\r\n",
                     (unsigned int)servo_clamp_angle(deg));
        }
        else
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: left set failed (0x%08lx)\r\n", (unsigned long)rslt);
        }
        return pdFALSE;
    }

    if (strcmp(sub_cmd, "r") == 0)
    {
        BaseType_t p2_len;
        const char *p2 = FreeRTOS_CLIGetParameter(pcCommandString, 2, &p2_len);
        char deg_str[16] = {0};
        uint16_t deg;
        cy_rslt_t rslt;

        if (!s_right.enabled)
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: right servo disabled\r\n");
            return pdFALSE;
        }

        if (p2 == NULL)
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nUsage: servo r <deg>\r\n");
            return pdFALSE;
        }

        snprintf(deg_str, sizeof(deg_str), "%.*s", (int)p2_len, p2);
        deg = (uint16_t)strtoul(deg_str, NULL, 10);

        rslt = servo_set_right_angle(deg);
        if (rslt == CY_RSLT_SUCCESS)
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: right=%u deg\r\n",
                     (unsigned int)servo_clamp_angle(deg));
        }
        else
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: right set failed (0x%08lx)\r\n", (unsigned long)rslt);
        }
        return pdFALSE;
    }

    if (strcmp(sub_cmd, "b") == 0)
    {
        BaseType_t p2_len;
        BaseType_t p3_len;
        const char *p2 = FreeRTOS_CLIGetParameter(pcCommandString, 2, &p2_len);
        const char *p3 = FreeRTOS_CLIGetParameter(pcCommandString, 3, &p3_len);
        char left_str[16] = {0};
        char right_str[16] = {0};
        uint16_t left_deg;
        uint16_t right_deg;
        cy_rslt_t rslt;

        if (!s_right.enabled)
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: right servo disabled (cannot set both)\r\n");
            return pdFALSE;
        }

        if ((p2 == NULL) || (p3 == NULL))
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nUsage: servo b <left_deg> <right_deg>\r\n");
            return pdFALSE;
        }

        snprintf(left_str, sizeof(left_str), "%.*s", (int)p2_len, p2);
        snprintf(right_str, sizeof(right_str), "%.*s", (int)p3_len, p3);
        left_deg = (uint16_t)strtoul(left_str, NULL, 10);
        right_deg = (uint16_t)strtoul(right_str, NULL, 10);

        rslt = servo_set_both_angles(left_deg, right_deg);
        if (rslt == CY_RSLT_SUCCESS)
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: left=%u deg right=%u deg\r\n",
                     (unsigned int)servo_clamp_angle(left_deg),
                     (unsigned int)servo_clamp_angle(right_deg));
        }
        else
        {
            snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: set both failed (0x%08lx)\r\n", (unsigned long)rslt);
        }
        return pdFALSE;
    }

    snprintf(pcWriteBuffer, xWriteBufferLen, "\r\nservo: invalid subcommand\r\n");
    return pdFALSE;
}

static const CLI_Command_Definition_t cmd_servo =
{
    "servo",
    "\r\nservo l <deg> | r <deg> | b <left_deg> <right_deg> | center | status\r\n",
    cli_handler_servo,
    -1
};

void task_servo_init(void)
{
    cy_rslt_t rslt_left;
    cy_rslt_t rslt_right;

    rslt_left = servo_channel_init(&s_left, SERVO_LEFT_PIN);
    rslt_right = servo_channel_init(&s_right, SERVO_RIGHT_PIN);
    s_servo_initialized = (rslt_left == CY_RSLT_SUCCESS) && (rslt_right == CY_RSLT_SUCCESS);

    FreeRTOS_CLIRegisterCommand(&cmd_servo);

    if (s_servo_initialized)
    {
        task_print_info("Servo PWM initialized (50 Hz)");
    }
    else
    {
        task_print_error("Servo init failed (left=0x%08lx right=0x%08lx)",
                         (unsigned long)rslt_left,
                         (unsigned long)rslt_right);
    }
}