/**
 * @file encoder_cli.c
 * @brief FreeRTOS-CLI Commands Implementation for Rotary Encoder
 * @version 1.0
 * @date 2026-02-18
 * 
 */

#include "encoder_cli.h"
#include "task_console.h"
#include <string.h>
#include <stdio.h>

/* Forward declarations for CLI callbacks */
static BaseType_t encoder_button_command(char *pcWriteBuffer, size_t xWriteBufferLen,
                                         const char *pcCommandString);
static BaseType_t encoder_detect_rotation_command(char *pcWriteBuffer, size_t xWriteBufferLen,
                                                  const char *pcCommandString);

/**
 * @brief CLI Command Definition for encoder_button
 */
static const CLI_Command_Definition_t encoder_button_cmd =
{
    .pcCommand = "encoder_button",
    .pcHelpString = "encoder_button:\r\n"
                   "    Check the current state of the encoder push button\r\n",
    .pxCommandInterpreter = encoder_button_command,
    .cExpectedNumberOfParameters = 0
};

/**
 * @brief CLI Command Definition for encoder_detect
 */
static const CLI_Command_Definition_t encoder_detect_cmd =
{
    .pcCommand = "encoder_detect",
    .pcHelpString = "encoder_detect [duration]:\r\n"
                   "    Detect if encoder has been rotated during specified duration (seconds)\r\n"
                   "    If no duration specified, default is 5 seconds\r\n",
    .pxCommandInterpreter = encoder_detect_rotation_command,
    .cExpectedNumberOfParameters = -1  /* Variable number of parameters */
};

/**
 * @brief encoder_status command implementation
 * @details Displays current encoder state including position, direction, and pulse count
 */
static BaseType_t encoder_status_command(char *pcWriteBuffer, size_t xWriteBufferLen,
                                         const char *pcCommandString)
{
    encoder_state_t state;
    cy_rslt_t rslt;
    const char *direction_str;
    
    (void)pcCommandString;  /* Unused parameter */
    
    /* Get current encoder state */
    rslt = rotary_encoder_get_state(&state);
    if (rslt != CY_RSLT_SUCCESS)
    {
        snprintf(pcWriteBuffer, xWriteBufferLen,
                "ERROR: Failed to read encoder state (0x%04lX)\r\n", rslt);
        return pdFALSE;
    }
    
    /* Determine direction string */
    switch (state.direction)
    {
        case ENCODER_DIR_CLOCKWISE:
            direction_str = "Clockwise";
            break;
        case ENCODER_DIR_COUNTER_CLOCKWISE:
            direction_str = "Counter-Clockwise";
            break;
        case ENCODER_DIR_STOPPED:
        default:
            direction_str = "Stopped";
            break;
    }
    
    /* Format output string */
    snprintf(pcWriteBuffer, xWriteBufferLen,
            "Encoder Status (Module 1):\r\n"
            "  Position:     %ld pulses\r\n"
            "  Direction:    %s\r\n"
            "  Total Count:  %lu pulses\r\n"
            "  Button State: %s\r\n",
            state.position,
            direction_str,
            state.pulse_count,
            state.button_pressed ? "Pressed" : "Released");
    
    return pdFALSE;  /* Command complete */
}

/**
 * @brief encoder_reset command implementation
 * @details Resets the encoder position counter and pulse count to zero
 */
static BaseType_t encoder_reset_command(char *pcWriteBuffer, size_t xWriteBufferLen,
                                        const char *pcCommandString)
{
    cy_rslt_t rslt;
    
    (void)pcCommandString;  /* Unused parameter */
    
    /* Reset encoder position */
    rslt = rotary_encoder_reset_position();
    if (rslt != CY_RSLT_SUCCESS)
    {
        snprintf(pcWriteBuffer, xWriteBufferLen,
                "ERROR: Failed to reset encoder (0x%04lX)\r\n", rslt);
        return pdFALSE;
    }
    
    snprintf(pcWriteBuffer, xWriteBufferLen,
            "Encoder reset successfully.\r\n"
            "Position: 0\r\nPulse Count: 0\r\n");
    
    return pdFALSE;  /* Command complete */
}

/**
 * @brief encoder_monitor command implementation
 * @details Monitor encoder events in real-time for a specified duration
 */
static BaseType_t encoder_monitor_command(char *pcWriteBuffer, size_t xWriteBufferLen,
                                          const char *pcCommandString)
{
    BaseType_t parameter_length;
    const char *parameter_str;
    uint32_t monitor_duration = 10;  /* Default 10 seconds */
    uint32_t start_time;
    encoder_state_t state;
    TickType_t end_time;
    const char *direction_str;
    
    /* Get optional parameter (duration in seconds) */
    parameter_str = FreeRTOS_CLIGetParameter(pcCommandString, 1, &parameter_length);
    if (parameter_str != NULL && parameter_length > 0)
    {
        monitor_duration = strtoul(parameter_str, NULL, 10);
        if (monitor_duration == 0 || monitor_duration > 60)
        {
            monitor_duration = 10;  /* Default if invalid */
        }
    }
    
    /* Initialize output */
    snprintf(pcWriteBuffer, xWriteBufferLen,
            "Monitoring encoder for %lu seconds...\r\n"
            "Press Ctrl+C to stop.\r\n"
            "Position | Direction      | Total Count\r\n"
            "----------+----------------+-------------\r\n",
            monitor_duration);
    
    start_time = xTaskGetTickCount();
    end_time = start_time + (monitor_duration * configTICK_RATE_HZ);
    
    /* Monitor loop */
    while (xTaskGetTickCount() < end_time)
    {
        rotary_encoder_get_state(&state);
        
        switch (state.direction)
        {
            case ENCODER_DIR_CLOCKWISE:
                direction_str = "CW";
                break;
            case ENCODER_DIR_COUNTER_CLOCKWISE:
                direction_str = "CCW";
                break;
            case ENCODER_DIR_STOPPED:
            default:
                direction_str = "Stopped";
                break;
        }
        
        snprintf(pcWriteBuffer, xWriteBufferLen,
                "  %6ld   | %-14s | %lu\r\n",
                state.position,
                direction_str,
                state.pulse_count);
        
        /* Write to console */
        task_print(pcWriteBuffer);
        
        /* Update every 100ms */
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    
    snprintf(pcWriteBuffer, xWriteBufferLen,
            "Monitoring complete.\r\n"
            "Final Position: %ld\r\n"
            "Final Count: %lu\r\n",
            state.position,
            state.pulse_count);
    
    return pdFALSE;  /* Command complete */
}


/**
 * @brief encoder_button command implementation
 * @details Display the current state of the encoder push button
 */
static BaseType_t encoder_button_command(char *pcWriteBuffer, size_t xWriteBufferLen,
                                         const char *pcCommandString)
{
    encoder_state_t state;
    cy_rslt_t rslt;
    
    (void)pcCommandString;  /* Unused parameter */
    
    /* Get current encoder state */
    rslt = rotary_encoder_get_state(&state);
    if (rslt != CY_RSLT_SUCCESS)
    {
        snprintf(pcWriteBuffer, xWriteBufferLen,
                "ERROR: Failed to read encoder state (0x%04lX)\r\n", rslt);
        return pdFALSE;
    }
    
    /* Format output string */
    snprintf(pcWriteBuffer, xWriteBufferLen,
            "Encoder Button State:\r\n"
            "  Button: %s\r\n",
            state.button_pressed ? "PRESSED" : "NOT PRESSED");
    
    return pdFALSE;  /* Command complete */
}

/**
 * @brief encoder_detect command implementation
 * @details Detect if encoder has been rotated during a specified time window
 */
static BaseType_t encoder_detect_rotation_command(char *pcWriteBuffer, size_t xWriteBufferLen,
                                                  const char *pcCommandString)
{
    BaseType_t parameter_length;
    const char *parameter_str;
    uint32_t duration = 5;  /* Default 5 seconds */
    uint32_t monitor_ticks;
    uint32_t end_time;
    encoder_state_t state_start;
    encoder_state_t state_end;
    int32_t position_change;
    
    (void)pcCommandString;  /* Unused parameter */
    
    /* Get optional parameter (duration in seconds) */
    parameter_str = FreeRTOS_CLIGetParameter(pcCommandString, 1, &parameter_length);
    if (parameter_str != NULL && parameter_length > 0)
    {
        duration = strtoul(parameter_str, NULL, 10);
        if (duration == 0 || duration > 60)
        {
            duration = 5;  /* Default if invalid */
        }
    }
    
    /* Record initial position */
    rotary_encoder_get_state(&state_start);
    
    snprintf(pcWriteBuffer, xWriteBufferLen,
            "Monitoring for encoder rotation...\r\n"
            "Duration: %lu seconds\r\n"
            "Waiting...\r\n",
            duration);
    task_print(pcWriteBuffer);
    
    /* Wait for specified duration */
    monitor_ticks = duration * configTICK_RATE_HZ;
    vTaskDelay(monitor_ticks);
    
    /* Record final position */
    rotary_encoder_get_state(&state_end);
    position_change = state_end.position - state_start.position;
    
    /* Format output string */
    if (position_change == 0)
    {
        snprintf(pcWriteBuffer, xWriteBufferLen,
                "No rotation detected.\r\n"
                "Position remained at: %ld\r\n",
                state_end.position);
    }
    else if (position_change > 0)
    {
        snprintf(pcWriteBuffer, xWriteBufferLen,
                "ROTATION DETECTED!\r\n"
                "Direction: Clockwise\r\n"
                "Position change: +%ld pulses\r\n"
                "Start: %ld -> End: %ld\r\n",
                position_change,
                state_start.position,
                state_end.position);
    }
    else
    {
        snprintf(pcWriteBuffer, xWriteBufferLen,
                "ROTATION DETECTED!\r\n"
                "Direction: Counter-Clockwise\r\n"
                "Position change: %ld pulses\r\n"
                "Start: %ld -> End: %ld\r\n",
                position_change,
                state_start.position,
                state_end.position);
    }
    
    return pdFALSE;  /* Command complete */
}

/**
 * @brief Register all encoder CLI commands
 */
void encoder_cli_register_commands(void)
{
    /* Register encoder_button command */
    FreeRTOS_CLIRegisterCommand(&encoder_button_cmd);
    
    /* Register encoder_detect command */
    FreeRTOS_CLIRegisterCommand(&encoder_detect_cmd);
}
