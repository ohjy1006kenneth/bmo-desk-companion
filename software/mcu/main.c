/**
 * @file main.c
 * @author Joe Krachey (jkrachey@wisc.edu)
 * @brief 
 * @version 0.1
 * @date 2024-05-14
 * 
 * @copyright Copyright (c) 2024
 * 
 */
#include "main.h"
#include "source/app_hw/task_console.h"
/*#include "source/app_hw/task_blink.h"*/
/*#include "source/app_hw/stepper_motor.h"*/

#include "source/app_hw/rotary_encoder.h"

/*#include "source/app_hw/encoder_cli.h"*/
#include "source/app_hw/task_imu.h"
#include "source/app_hw/task_mlx90641_capture.h"
#include "source/app_hw/task_servo.h"

#include "source/app_hw/task_encoder_monitor.h"
#include "source/app_hw/task_mlx90641_stream.h"
#include "source/app_hw/task_rc522.h"
#include "source/app_hw/spi.h"
#include "source/app_hw/i2c.h"
#include "source/app_hw/pi_cli.h"
#include "cy_scb_uart.h"


int main(void)
{
    cy_rslt_t rslt;

    /* Initialize the device and board peripherals */
    rslt = cybsp_init() ;
    CY_ASSERT(rslt == CY_RSLT_SUCCESS);

    __enable_irq();

    spi_init(MODULE_SITE_1);

    task_console_init();
    Cy_SCB_UART_PutString(CONSOLE_SCB, "\r\nBOOT: console-only bringup\r\n");

    task_rc522_init();

    // task_blink_init();

    // stepper_motor_init();

    /* Initialize rotary encoder with new pin mappings */
    rslt = rotary_encoder_init();
    CY_ASSERT(rslt == CY_RSLT_SUCCESS);

    task_servo_init();

    task_imu_init();

    /* Initialize thermal camera capture and monitoring */
    task_mlx90641_capture_init();

    // /* Start encoder monitor task */
    task_encoder_monitor_init();

    // /* Auto-start thermal monitoring (capture task picks this up after scheduler starts) */
    // mlx_init_thermal_monitor();

    /* Register the Raspberry-Pi-facing command surface. */
    pi_cli_register_commands();

    /* Start the FreeRTOS scheduler */
    vTaskStartScheduler();
    
    for (;;)
    {
    }
}

/* [] END OF FILE */
