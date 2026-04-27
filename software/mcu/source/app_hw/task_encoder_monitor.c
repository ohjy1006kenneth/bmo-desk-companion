#include "FreeRTOS.h"
#include "task.h"
#include "source/app_hw/rotary_encoder.h"
#include "source/app_hw/task_console.h"


static void task_encoder_monitor(void *param)
{
    encoder_state_t last_state = {0};
    encoder_state_t curr_state;
    cy_rslt_t rslt;

    /* Initial read */
    rotary_encoder_get_state(&last_state);

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10)); // check every 10ms for responsiveness
        rslt = rotary_encoder_get_state(&curr_state);
        if (rslt == CY_RSLT_SUCCESS) {
            if (curr_state.position > last_state.position) {
                task_print("encoder: right\r\n");
            } else if (curr_state.position < last_state.position) {
                task_print("encoder: left\r\n");
            }
            if (!last_state.button_pressed && curr_state.button_pressed) {
                task_print("encoder: button\r\n");
            }
            last_state = curr_state;
        }
    }
}

void task_encoder_monitor_init(void)
{
    xTaskCreate(task_encoder_monitor, "Task_EncoderMonitor", configMINIMAL_STACK_SIZE + 128, NULL, configMAX_PRIORITIES - 5, NULL);
}
