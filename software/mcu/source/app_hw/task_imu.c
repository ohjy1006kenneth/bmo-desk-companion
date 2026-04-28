#include "task_imu.h"
#include "cyhal.h"
#include "cybsp.h"

#include "task_console.h"

static cyhal_i2c_t i2c_bus_obj;

/* IMU I2C Pins */
#define I2C_SCL P10_0
#define I2C_SDA P10_1
/* Old pins (P6_4 and P6_5 are now used for thermal sensor) */
// #define I2C_SCL P6_4
// #define I2C_SDA P6_5


/******************************************************************************/
/* Function Declarations                                                      */
/******************************************************************************/

static void timer_callback_imu(TimerHandle_t xTimer);

static void task_imu(void *param);

static BaseType_t cli_handler_imu(
    char *pcWriteBuffer,
    size_t xWriteBufferLen,
    const char *pcCommandString);

void task_imu_monitor(void *param);
uint8_t imu_data_ready(void);
void imu_read_accel(int16_t *ax, int16_t *ay, int16_t *az);
void imu_read_gyro(int16_t *gx, int16_t *gy, int16_t *gz);

/******************************************************************************/
/* Global Variables                                                           */
/******************************************************************************/
/* Queue used to send commands used to control the status LED */
QueueHandle_t q_imu = NULL;

/* Timer Handle used to toggle the status LED on/off */
TimerHandle_t imu_timer;

static TaskHandle_t imu_task_handle = NULL;

static volatile BaseType_t g_imu_enabled = pdFALSE;

/* Latched by task_imu_monitor; preserves last known zone while in dead bands. */
static volatile imu_orientation_t s_current_orientation = IMU_ORIENT_UNKNOWN;

/* The CLI command definition for the imu command */
static const CLI_Command_Definition_t xImu =
    {
        "imu",                      /* command text */
        "\r\nimu < on | off >\r\n", /* command help text */
        cli_handler_imu,            /* The function to run. */
        1                             /* The user can enter 1 parameters */
};

/******************************************************************************/
/* Static Function Definitions                                                */
/******************************************************************************/

/* This is the callback function for the imu_timer.  When the FreeRTOS timer
   expires, this function is called to toggle the the status LED on/off.*/
static void timer_callback_imu(TimerHandle_t xTimer)
{
  (void)xTimer;
    if (g_imu_enabled && imu_task_handle != NULL)
    {
        xTaskNotifyGive(imu_task_handle);
    }
}

void i2c_scan(void)
{
    uint8_t dummy = 0;

    for (uint8_t addr = 0x08; addr < 0x78; addr++)
    {
        cy_rslt_t result = cyhal_i2c_master_write(
            &i2c_bus_obj,
            addr,
            &dummy,
            0,
            0,
            true);

        if (result == CY_RSLT_SUCCESS)
        {
            task_print_info("I2C device found at 0x%02X\r\n", addr);
        }
    }
}

#define IMU_ADDR 0x6A

void i2c_write_reg(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = {reg, val};

    cyhal_i2c_master_write(
        &i2c_bus_obj,
        IMU_ADDR,
        buf,
        2,
        0,
        true);
}

void i2c_read_reg(uint8_t reg, uint8_t *buf, uint8_t len)
{
    cyhal_i2c_master_write(
        &i2c_bus_obj,
        IMU_ADDR,
        &reg,
        1,
        0,
        true);

    cyhal_i2c_master_read(
        &i2c_bus_obj,
        IMU_ADDR,
        buf,
        len,
        0,
        true);
}

/* This task receives commands from the blink message queue to either enable
   or disable blinking blink_timer.*/
static void task_imu(void *param)
{
    imu_message_type_t message_type;

    int16_t ax, ay, az;
    int16_t gx, gy, gz;

    vTaskDelay(pdMS_TO_TICKS(1000));

    /* Repeatedly running part of the task */
    for (;;)
    {
        TickType_t wait = g_imu_enabled ? 0 : portMAX_DELAY;

        if (xQueueReceive(q_imu, &message_type, wait) == pdPASS)
        {
            if (message_type == IMU_OFF)
            {
                g_imu_enabled = pdFALSE;

                task_print_info("IMU OFF\r\n");
                xTimerStop(imu_timer, 0);
                continue;
            }
            else if (message_type == IMU_ON)
            {
                g_imu_enabled = pdTRUE;

                task_print_info("IMU ON\r\n");
                xTimerStart(imu_timer, 0);
            }
        }

        /* Wait for timer notification */
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000)) == 0)
        {
            task_print_error("No timer ticks (notify timeout)\r\n");
            continue;
        }

        uint8_t status = imu_data_ready();
        task_print_info("IMU status: 0x%02X\r\n", status);

        /* Read IMU */
        if (status & 0x01) imu_read_accel(&ax, &ay, &az);
        if (status & 0x02) imu_read_gyro(&gx, &gy, &gz);

        task_print_info("AX:%d AY:%d AZ:%d GX:%d GY:%d GZ:%d\r\n", ax, ay, az, gx, gy, gz);
    }
}

/* FreeRTOS CLI Handler for the 'imu' command */
static BaseType_t cli_handler_imu(
    char *pcWriteBuffer,
    size_t xWriteBufferLen,
    const char *pcCommandString)
{
    const char *pcParameter;
    BaseType_t xParameterStringLength, xReturn;
    imu_message_type_t imu_type;

    configASSERT(pcWriteBuffer);
    memset(pcWriteBuffer, 0, xWriteBufferLen);

    pcParameter = FreeRTOS_CLIGetParameter(pcCommandString, 1, &xParameterStringLength);
    if (pcParameter == NULL || xParameterStringLength <= 0)
    {
        snprintf(pcWriteBuffer, xWriteBufferLen, "Usage: imu <on|off>\r\n");
        return pdFALSE;
    }

    /* Copy ONLY the parameter to pcWriteBuffer */
    memset(pcWriteBuffer, 0x00, xWriteBufferLen);
    strncat(pcWriteBuffer, pcParameter, xParameterStringLength);

    if (strcmp(pcWriteBuffer, "on") == 0)
    {
        imu_type = IMU_ON;
    }
    else if (strcmp(pcWriteBuffer, "off") == 0)
    {
        imu_type = IMU_OFF;
    }
    else
    {
        /* Return a string indicating an invalid parameter. */
        memset(pcWriteBuffer, 0x00, xWriteBufferLen);
        sprintf(pcWriteBuffer, "Error... invalid parameter\n\r");
        xReturn = pdFALSE;
        return xReturn;
    }

    //  Send the message to the imu task
    xQueueSendToBack(q_imu, &imu_type, portMAX_DELAY);

    /* Indicate that the command has completed */
    xReturn = pdFALSE;

    return xReturn;
}

/******************************************************************************/
/* Public Function Definitions                                                */
/******************************************************************************/
// Initialization: set up hardware and create tasks
void task_imu_init(void)
{
    cy_rslt_t rslt;

    // Initialize I2C
    cyhal_i2c_cfg_t i2c_config = {
        .is_slave = false,
        .address = 0,
        .frequencyhal_hz = 400000 // 400kHz
    };

    rslt = cyhal_i2c_init(&i2c_bus_obj, I2C_SDA, I2C_SCL, NULL);
    if (rslt == CY_RSLT_SUCCESS)
    {
        cyhal_i2c_configure(&i2c_bus_obj, &i2c_config);
    }

    i2c_scan();

    task_print_info("Reading WHOAMI...\r\n");

    uint8_t id;
    i2c_read_reg(0x0F, &id, 1);

    task_print_info("WHOAMI: 0x%02X\r\n", id);

    // Hardware setup
    uint8_t val;

    val = 0x40; 
    // 0100 0000
    // ODR = 104Hz
    // FS = ±2g
    i2c_write_reg(0x10, val);

    val = 0x40;
    // 104Hz gyro
    // 250 dps
    i2c_write_reg(0x11, val);

    // RTOS setup
    /* Create the Queue used to control blinking of the status LED*/
    q_imu = xQueueCreate(4, sizeof(imu_message_type_t));

    /* Register the CLI command */
    FreeRTOS_CLIRegisterCommand(&xImu);

    /* Create the imu timer */
    imu_timer = xTimerCreate(
        "Imu Timer",
        pdMS_TO_TICKS(300),
        true,
        0,
        timer_callback_imu);

    /* Create the task that will control the status LED */
    xTaskCreate(
        task_imu,
        "Task_Imu",
        2024,
        NULL,
        configMAX_PRIORITIES - 6,
        &imu_task_handle);

    /* Create the continuous IMU monitor task */
    xTaskCreate(
        task_imu_monitor,
        "Task_ImuMonitor",
        1024,
        NULL,
        configMAX_PRIORITIES - 5,
        NULL);
}

/******************************************************************************/
/* Non-Static Function Implementations                                        */
/******************************************************************************/

void task_imu_monitor(void *param)
{
    (void)param;
    
    int16_t last_ax = 0, last_ay = 0, last_az = 0;
    int16_t last_gx = 0, last_gy = 0, last_gz = 0;
    int16_t curr_ax, curr_ay, curr_az;
    int16_t curr_gx, curr_gy, curr_gz;
    uint8_t status;
    int16_t threshold = 200;
    int last_orientation = -1; // -1 = unknown, 0 = 45 forward, 1 = upright, 2 = 45 back, 3 = flat
    int curr_orientation;
    
    vTaskDelay(pdMS_TO_TICKS(1000));
    
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(100)); // check every 100ms
        
        status = imu_data_ready();
        
        // Read IMU data
        if (status & 0x01) imu_read_accel(&curr_ax, &curr_ay, &curr_az);
        if (status & 0x02) imu_read_gyro(&curr_gx, &curr_gy, &curr_gz);
        
        // Determine orientation based on ay and az values
        curr_orientation = -1;
        if (curr_ay < 2000) {
            curr_orientation = 3; // flat
        } else if (curr_ay > 15000) {
            curr_orientation = 1; // upright
        } else if (curr_ay >= 11000 && curr_ay <= 15500 && curr_az < -6000) {
            curr_orientation = 0; // 45 forward (AZ is negative)
        } else if (curr_ay >= 8000 && curr_ay <= 14500 && curr_az > 7000) {
            curr_orientation = 2; // 45 back (AZ is positive)
        }
        
        // Latch for external consumers (pi_cli snapshot) — keep last known on -1
        if (curr_orientation != -1) {
            s_current_orientation = (imu_orientation_t)curr_orientation;
        }

        // Print orientation if it changed
        if (curr_orientation != last_orientation && curr_orientation != -1) {
            switch (curr_orientation) {
                case 0:
                    task_print("45 forward\r\n");
                    break;
                case 1:
                    task_print("upright\r\n");
                    break;
                case 2:
                    task_print("45 back\r\n");
                    break;
                case 3:
                    task_print("flat\r\n");
                    break;
            }
            last_orientation = curr_orientation;
        }
    }
}

imu_orientation_t imu_get_orientation(void)
{
    return s_current_orientation;
}

const char *imu_orientation_str(imu_orientation_t o)
{
    switch (o)
    {
        case IMU_ORIENT_45_FORWARD: return "45_forward";
        case IMU_ORIENT_UPRIGHT:    return "upright";
        case IMU_ORIENT_45_BACK:    return "45_back";
        case IMU_ORIENT_FLAT:       return "flat";
        case IMU_ORIENT_UNKNOWN:    /* fallthrough */
        default:                    return "unknown";
    }
}

uint8_t imu_data_ready(void)
{
    uint8_t status;
    i2c_read_reg(0x1E, &status, 1);
    return status & 0x03; 
}

void imu_read_accel(int16_t *ax, int16_t *ay, int16_t *az)
{
    uint8_t buf[6];
    i2c_read_reg(0x28, buf, 6);
    *ax = (int16_t)(buf[1] << 8 | buf[0]);
    *ay = (int16_t)(buf[3] << 8 | buf[2]);
    *az = (int16_t)(buf[5] << 8 | buf[4]);
}

void imu_read_gyro(int16_t *gx, int16_t *gy, int16_t *gz)
{
    uint8_t buf[6];
    i2c_read_reg(0x22, buf, 6);
    *gx = (int16_t)(buf[1] << 8 | buf[0]);
    *gy = (int16_t)(buf[3] << 8 | buf[2]);
    *gz = (int16_t)(buf[5] << 8 | buf[4]);
}