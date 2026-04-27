#include "task_servo.h"

static void task_servo(void *param)
{
    (void)param;

    cyhal_gpio_init(SERVO_PIN, CYHAL_GPIO_DIR_OUTPUT, CYHAL_GPIO_DRIVE_STRONG, 0);

    for (;;)
    {
        cyhal_gpio_write(SERVO_PIN, 1);
        vTaskDelay(pdMS_TO_TICKS(2000));

        cyhal_gpio_write(SERVO_PIN, 0);
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void task_servo_init(void)
{
    xTaskCreate(task_servo,
                "Task_Servo",
                configMINIMAL_STACK_SIZE * 2,
                NULL,
                configMAX_PRIORITIES - 6,
                NULL);
}