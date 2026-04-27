/**
 * @file pi_cli.h
 * @brief Raspberry Pi-facing CLI command surface.
 *
 * Registers a set of `pi_*` FreeRTOS-CLI commands that share the existing
 * console UART (SCB5 / KitProg3 USB bridge). Each command produces a single
 * deterministic line of output: `OK[ k=v...]\n` on success, `ERR <reason>\n`
 * on failure. This is the stable protocol used by the raspberry-pi/ Python
 * driver; existing human-oriented commands (imu, rc522scan, mlx*, etc.) are
 * unchanged.
 */
#ifndef __PI_CLI_H__
#define __PI_CLI_H__

void pi_cli_register_commands(void);

#endif /* __PI_CLI_H__ */
