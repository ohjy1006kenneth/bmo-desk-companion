#ifndef __TASK_AMPLIFIER_H__
#define __TASK_AMPLIFIER_H__

#include "main.h"
#include "source/app_hw/ece453_pins.h"
#include "FreeRTOS_CLI.h"

typedef enum
{
    AMP_STOP = 0,
    AMP_START = 1
} amp_message_type_t;

extern QueueHandle_t q_amplifier;
void task_amplifier_init(void);

#endif
