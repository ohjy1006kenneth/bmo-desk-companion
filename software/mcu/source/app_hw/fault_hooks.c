#include "FreeRTOS.h"
#include "task.h"

#include "cy_device_headers.h"
#include "cy_syslib.h"
#include "cy_scb_uart.h"

#include "task_console.h" /* for CONSOLE_SCB */

#include <stdint.h>
#include <stddef.h>

static void fault_uart_put(uint8_t b)
{
    /* Best-effort: write directly via PDL (no RTOS, no malloc). */
    Cy_SCB_UART_Put(CONSOLE_SCB, b);
}

static void fault_uart_write(const uint8_t *p, size_t n)
{
    if (!p) return;
    for (size_t i = 0; i < n; i++)
    {
        fault_uart_put(p[i]);
    }
}

static void fault_banner(const char tag[2])
{
    /* Distinctive binary marker so it's visible in hex logs. */
    static const uint8_t pre[] = {0xDE, 0xAD, 0xBE, 0xEF};
    fault_uart_write(pre, sizeof pre);

    fault_uart_put((uint8_t)tag[0]);
    fault_uart_put((uint8_t)tag[1]);

    /* newline */
    fault_uart_put('\r');
    fault_uart_put('\n');
}

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;

    taskDISABLE_INTERRUPTS();
    fault_banner("SO");

    /* Print task name best-effort (ASCII). */
    if (pcTaskName)
    {
        while (*pcTaskName)
        {
            fault_uart_put((uint8_t)*pcTaskName++);
        }
        fault_uart_put('\r');
        fault_uart_put('\n');
    }

    for (;;)
    {
        /* Halt */
    }
}

void vApplicationMallocFailedHook(void)
{
    taskDISABLE_INTERRUPTS();
    fault_banner("MF");
    for (;;)
    {
        /* Halt */
    }
}

void HardFault_Handler(void)
{
    taskDISABLE_INTERRUPTS();
    fault_banner("HF");
    for (;;)
    {
        /* Halt */
    }
}

void MemManage_Handler(void)
{
    taskDISABLE_INTERRUPTS();
    fault_banner("MM");
    for (;;)
    {
        /* Halt */
    }
}

void BusFault_Handler(void)
{
    taskDISABLE_INTERRUPTS();
    fault_banner("BF");
    for (;;)
    {
        /* Halt */
    }
}

void UsageFault_Handler(void)
{
    taskDISABLE_INTERRUPTS();
    fault_banner("UF");
    for (;;)
    {
        /* Halt */
    }
}

