/**
 * @file encoder_cli.h
 * @brief FreeRTOS-CLI Commands for Rotary Encoder
 * @version 1.0
 * @date 2026-02-18
 * 
 */

#ifndef __ENCODER_CLI_H__
#define __ENCODER_CLI_H__

#include "main.h"
#include "rotary_encoder.h"
#include "FreeRTOS_CLI.h"

/**
 * @brief Register all encoder CLI commands
 * @details Registers the following commands:
 *          - encoder_status: Display current encoder state
 *          - encoder_reset: Reset position counter
 *          - encoder_monitor: Monitor encoder in real-time
 * @return void
 */
void encoder_cli_register_commands(void);

#endif /* __ENCODER_CLI_H__ */
