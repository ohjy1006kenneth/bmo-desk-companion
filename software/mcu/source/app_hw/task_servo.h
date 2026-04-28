#ifndef __TASK_SERVO_H__
#define __TASK_SERVO_H__

#include "main.h"

/* Existing single-servo pin definition (preserved for compatibility). */
#define SERVO_PIN                 P10_3

/* Servo pin configuration */
#define SERVO_LEFT_PIN            P10_3
#ifndef SERVO_RIGHT_PIN
#define SERVO_RIGHT_PIN           P10_2
#endif

/* Set to 1 when a right servo pin is wired and configured. */
#ifndef SERVO_ENABLE_RIGHT
#define SERVO_ENABLE_RIGHT        (1u)
#endif

/* Custom timing: 1 ms = 0 deg, 4 ms = 180 deg (linear). */
#define SERVO_PERIOD_US           (20000u)
#define SERVO_MIN_PULSE_US        (1000u)
#define SERVO_CENTER_PULSE_US     (2500u)
#define SERVO_MAX_PULSE_US        (4000u)

#define SERVO_MIN_ANGLE_DEG       (0u)
#define SERVO_MAX_ANGLE_DEG       (180u)

typedef struct
{
    bool initialized;
    bool left_enabled;
    bool right_enabled;
    uint16_t left_angle_deg;
    uint16_t right_angle_deg;
    uint16_t left_pulse_us;
    uint16_t right_pulse_us;
} servo_status_t;

void task_servo_init(void);
cy_rslt_t servo_set_left_angle(uint16_t angle_deg);
cy_rslt_t servo_set_right_angle(uint16_t angle_deg);
cy_rslt_t servo_set_both_angles(uint16_t left_angle_deg, uint16_t right_angle_deg);
cy_rslt_t servo_center(void);
void servo_get_status(servo_status_t *status);

#endif