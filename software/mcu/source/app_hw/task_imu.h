#ifndef __TASK_IMU_H__
#define __TASK_IMU_H__

#include "main.h"

/* message type */
typedef enum
{
    IMU_OFF = 0,
    IMU_ON = 1
} imu_message_type_t;

/* Coarse orientation classified from accelerometer ay */
typedef enum
{
    IMU_ORIENT_UNKNOWN    = -1,
    IMU_ORIENT_45_FORWARD = 0,
    IMU_ORIENT_UPRIGHT    = 1,
    IMU_ORIENT_45_BACK    = 2,
    IMU_ORIENT_FLAT       = 3,
} imu_orientation_t;

extern QueueHandle_t q_imu;
void task_imu_init(void);

// Prototypes for IMU monitor and helpers
void task_imu_monitor(void *param);
uint8_t imu_data_ready(void);
void imu_read_accel(int16_t *ax, int16_t *ay, int16_t *az);
void imu_read_gyro(int16_t *gx, int16_t *gy, int16_t *gz);

imu_orientation_t imu_get_orientation(void);
const char *imu_orientation_str(imu_orientation_t o);

#endif
