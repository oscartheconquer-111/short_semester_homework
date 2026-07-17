#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ohos_init.h"
#include "cmsis_os2.h"
#include "wifi_connect.h"
#include "oc_mqtt.h"
#include "Peripheral.h"
#include "hal_bsp_sht20.h"
#include "hal_bsp_ap3216c.h"
#include "hal_bsp_ssd1306.h"
#include "hal_bsp_nfc.h"
#include "iot_gpio.h"
#include "hi_io.h"
#include "iot_errno.h"
#include "iot_i2c.h"
#include "cJSON.h"
#include "mpu6050.h"
#include "iot_uart.h"
#include "hi_uart.h"

//970b82b64056f36bd3f3154910cb54ced42328589f3c057199b204efed80dea9 原密码
//135f3ee68d4f68eb5719ae0472d05869a27b3a7b0e13e86e6387efd1f426ff01 新
//6a55d4087f2e6c302f850233_20240712_0_0_2026071501原CLIENT_ID
//6a55d4087f2e6c302f850233_20240712_0_0_2026071503新
/************************ 宏定义 ************************/
#define MSGQUEUE_OBJECTS        16
#define CLIENT_ID               "6a55d4087f2e6c302f850233_20240712_0_0_2026071503"
#define USERNAME               "6a55d4087f2e6c302f850233_20240712"
#define PASSWORD               "135f3ee68d4f68eb5719ae0472d05869a27b3a7b0e13e86e6387efd1f426ff01"
#define WIFI_SSID_MANUAL       "lucky_kitty"
#define WIFI_PWD_MANUAL        "1k371x3L"
#define OLED_LINE_BUF_LEN      20
#define NFC_STORE_BUF_LEN      20
#define IO_BUZZER              HI_IO_NAME_GPIO_0
#define IO_MOTOR_RGB_RED       HI_IO_NAME_GPIO_1
#define MPU_MOVE_THRESHOLD     3500
#define SHAKE_DEBOUNCE_N       3       // 连续N次超阈值才认定震动
#define MOVE_ALARM_DELAY_MS    1500    // 静置超时自动关闭
#define POWER_ON_LOCK_MS       20000  // 上电20秒内完全禁止自动报警
#define UART_GPS_BUF_SIZE      512
#define GPS_TASK_DELAY_MS      1000

/************************ 全局变量 ************************/
uint8_t displayBuff[OLED_LINE_BUF_LEN] = {0};
uint8_t ssd[NFC_STORE_BUF_LEN] = {0};
uint8_t secret[NFC_STORE_BUF_LEN] = {0};
uint8_t Keep_Ssd_Flag = 0;
uint8_t Keep_Sec_Flag = 0;
uint8_t Keep_Ssd_long = 0;
uint8_t Keep_Sec_long = 0;

typedef enum
{
    en_msg_cmd = 0,
    en_msg_report,
} en_msg_type_t;

typedef struct
{
    char *request_id;
    char *payload;
} cmd_t;

typedef struct
{
    int lum;
    int temp;
    int hum;
    char Longitude[16];
    char Latitude[16];
} report_t;

typedef struct
{
    en_msg_type_t msg_type;
    union
    {
        cmd_t cmd;
        report_t report;
    } msg;
} app_msg_t;

typedef enum
{
    BUZ_SRC_NONE = 0,
    BUZ_SRC_MPU_AUTO,   // 震动自动报警
    BUZ_SRC_REMOTE,     // 云端远程蜂鸣
} buz_source_t;

typedef struct
{
    uint8_t motor_lock;
    buz_source_t buz_source;  // 当前蜂鸣由谁触发
    uint8_t beep_mute;        // 静音：屏蔽震动自动报警
    uint8_t power_on_lock;    // 上电锁定标志，为1时完全禁止自动报警
} app_cb_t;
static app_cb_t g_app_cb = {0, BUZ_SRC_NONE, 0, 1}; // 上电默认锁定自动报警

osMessageQueueId_t mid_MsgQueue;
osMutexId_t mutex_id;
float temperature = 0.0f, humidity = 0.0f;
uint16_t ir = 0, als = 0, ps = 0;
app_msg_t *app_msg_down = NULL;
char *app_msg_request_id = NULL;

/************************ GPS（移植自 8.0_Uart_GPS） ************************/
typedef struct
{
    int     lat_deg;   // 纬度 度
    double  lat_min;   // 纬度 分(含小数)
    int     lon_deg;   // 经度 度
    double  lon_min;   // 经度 分(含小数)
    uint8_t valid;     // 定位有效标志(A=有效)
    uint8_t northern;  // 1=北纬 0=南纬
    uint8_t east;      // 1=东经 0=西经
} GPS_INFO;
static GPS_INFO g_gps = {0, 0.0, 0, 0.0, 0, 0, 0};
static uint8_t g_gps_buf[UART_GPS_BUF_SIZE] = {0};
static osMutexId_t gps_mutex_id = NULL;

/************************ 外设工具函数 ************************/
static void Buzzer_Set(uint8_t val)
{
    // 低电平触发型蜂鸣器：val=1 输出低电平→鸣叫；val=0 输出高电平→关闭
    IoTGpioSetOutputVal(IO_BUZZER, val ? IOT_GPIO_VALUE0 : IOT_GPIO_VALUE1);
}
static uint8_t Buzzer_IsActive(void)
{
    return g_app_cb.buz_source != BUZ_SRC_NONE;
}
// 远程来源优先：REMOTE 激活时不允许 MPU_AUTO 抢占
static void Buzzer_Activate(buz_source_t src)
{
    if (src == BUZ_SRC_NONE)
        return;
    if (g_app_cb.buz_source == BUZ_SRC_REMOTE && src == BUZ_SRC_MPU_AUTO)
        return;
    g_app_cb.buz_source = src;
    Buzzer_Set(1);
}
// 只关闭属于本来源的蜂鸣，避免误关另一个来源
static void Buzzer_Deactivate(buz_source_t src)
{
    if (g_app_cb.buz_source != src)
        return;
    g_app_cb.buz_source = BUZ_SRC_NONE;
    Buzzer_Set(0);
}
static void Lock_RedLight_Set(uint8_t val)
{
    IoTGpioSetOutputVal(IO_MOTOR_RGB_RED, val ? IOT_GPIO_VALUE1 : IOT_GPIO_VALUE0);
    g_app_cb.motor_lock = val;
}

/************************ MQTT上报函数 ************************/
static void deal_report_msg(report_t *report)
{
    oc_mqtt_profile_service_t service_env;
    oc_mqtt_profile_kv_t temp_kv, hum_kv, lock_kv, alarm_kv, lon_kv, lat_kv;
    memset(&service_env, 0, sizeof(service_env));
    service_env.service_id = "Environment";
    service_env.service_property = &temp_kv;

    memset(&temp_kv, 0, sizeof(temp_kv));
    temp_kv.key = "Temperature";
    temp_kv.value = &report->temp;
    temp_kv.type = EN_OC_MQTT_PROFILE_VALUE_INT;
    temp_kv.nxt = &hum_kv;

    memset(&hum_kv, 0, sizeof(hum_kv));
    hum_kv.key = "Humidity";
    hum_kv.value = &report->hum;
    hum_kv.type = EN_OC_MQTT_PROFILE_VALUE_INT;
    hum_kv.nxt = &lock_kv;

    memset(&lock_kv, 0, sizeof(lock_kv));
    lock_kv.key = "MotorStatus";
    lock_kv.value = g_app_cb.motor_lock ? "LOCKED" : "UNLOCK";
    lock_kv.type = EN_OC_MQTT_PROFILE_VALUE_STRING;
    lock_kv.nxt = &alarm_kv;

    memset(&alarm_kv, 0, sizeof(alarm_kv));
    alarm_kv.key = "MoveAlarm";
    alarm_kv.value = Buzzer_IsActive() ? "ON" : "OFF";
    alarm_kv.type = EN_OC_MQTT_PROFILE_VALUE_STRING;
    alarm_kv.nxt = &lon_kv;

    memset(&lon_kv, 0, sizeof(lon_kv));
    lon_kv.key = "Longitude";
    lon_kv.value = report->Longitude;
    lon_kv.type = EN_OC_MQTT_PROFILE_VALUE_STRING;
    lon_kv.nxt = &lat_kv;

    memset(&lat_kv, 0, sizeof(lat_kv));
    lat_kv.key = "Latitude";
    lat_kv.value = report->Latitude;
    lat_kv.type = EN_OC_MQTT_PROFILE_VALUE_STRING;
    lat_kv.nxt = NULL;

    oc_mqtt_profile_propertyreport(USERNAME, &service_env);
    printf("[INFO] 传感器状态上报完成\r\n");
}

int oc_cmd_get_request_id_len(uint8_t *topic_data, size_t topic_size)
{
    char *p = strchr((char *)topic_data, '=');
    if (p != NULL)
    {
        return (topic_size - ((uint8_t *)p - topic_data) - 1);
    }
    return 0;
}

void oc_cmd_rsp_cb(uint8_t *topic_data, size_t topic_size, uint8_t *recv_data, __attribute__((unused)) size_t recv_size, uint8_t **resp_data, size_t *resp_size)
{
    int len = oc_cmd_get_request_id_len(topic_data, topic_size);
    osMutexAcquire(mutex_id, osWaitForever);

    app_msg_request_id = malloc(len + 1);
    if (app_msg_request_id != NULL)
    {
        memset(app_msg_request_id, 0x00, len + 1);
        memcpy(app_msg_request_id, topic_data + topic_size - len, len);
    }

    app_msg_down = malloc(sizeof(app_msg_t));
    if (app_msg_down != NULL && app_msg_request_id != NULL)
    {
        app_msg_down->msg_type = en_msg_cmd;
        app_msg_down->msg.cmd.payload = (char *)recv_data;
        app_msg_down->msg.cmd.request_id = app_msg_request_id;
        int ret = osMessageQueuePut(mid_MsgQueue, &app_msg_down, 0U, osWaitForever);
        if (ret != osOK)
        {
            free(app_msg_down);
            free(app_msg_request_id);
            app_msg_down = NULL;
            app_msg_request_id = NULL;
            printf("[ERROR] 云端命令入队失败\r\n");
        }
    }
    osMutexRelease(mutex_id);
    *resp_data = NULL;
    *resp_size = 0;
}

/************************ 云端命令解析 ************************/
static void deal_cmd_msg(cmd_t *cmd)
{
    cJSON *obj_root;
    cJSON *obj_cmdname;
    cJSON *obj_paras;
    cJSON *obj_para;
    int cmdret = 1;
    const char *resp_cmd_name = "Environment: Control_Valves";
    oc_mqtt_profile_cmdresp_t cmdresp;

    obj_root = cJSON_Parse(cmd->payload);
    if (NULL == obj_root)
    {
        cmdret = -1;
        goto EXIT_JSONPARSE;
    }

    obj_cmdname = cJSON_GetObjectItem(obj_root, "command_name");
    if (NULL == obj_cmdname)
    {
        cmdret = -2;
        goto EXIT_CMDOBJ;
    }
    const char *cmd_name = cJSON_GetStringValue(obj_cmdname);

    // 继电器红灯
    if (0 == strcmp(cmd_name, "Environment: Control_Valves"))
    {
        resp_cmd_name = "Environment: Control_Valves";
        obj_paras = cJSON_GetObjectItem(obj_root, "Paras");
        if (NULL == obj_paras)
        {
            cmdret = -3;
            goto EXIT_OBJPARAS;
        }
        obj_para = cJSON_GetObjectItem(obj_paras, "Motor");
        if (NULL == obj_para)
        {
            cmdret = -4;
            goto EXIT_OBJPARA;
        }
        if (0 == strcmp(cJSON_GetStringValue(obj_para), "ON"))
        {
            Lock_RedLight_Set(1);
            printf("[LOCK] 红灯亮，继电器闭合\r\n");
        }
        else
        {
            Lock_RedLight_Set(0);
            printf("[LOCK] 红灯灭，继电器断开\r\n");
        }
    }
    // 远程蜂鸣（优先级高于震动自动报警，不会被MPU自动关闭）
    else if (0 == strcmp(cmd_name, "Environment: Control_G"))
    {
        resp_cmd_name = "Environment: Control_G";
        obj_paras = cJSON_GetObjectItem(obj_root, "Paras");
        if (NULL == obj_paras)
        {
            cmdret = -3;
            goto EXIT_OBJPARAS;
        }
        obj_para = cJSON_GetObjectItem(obj_paras, "RGB_G");
        if (NULL == obj_para)
        {
            cmdret = -4;
            goto EXIT_OBJPARA;
        }
        if (0 == strcmp(cJSON_GetStringValue(obj_para), "ON"))
        {
            g_app_cb.beep_mute = 0;                 // 远程开启同时解除静音
            Buzzer_Activate(BUZ_SRC_REMOTE);
            printf("[BEEP] 远程蜂鸣开启\r\n");
        }
        else if (0 == strcmp(cJSON_GetStringValue(obj_para), "OFF"))
        {
            Buzzer_Deactivate(BUZ_SRC_REMOTE);
            printf("[BEEP] 远程蜂鸣关闭\r\n");
        }
    }
    // 静音控制：专门屏蔽/恢复震动自动报警，不影响远程蜂鸣
    else if (0 == strcmp(cmd_name, "Environment: Control_Mute"))
    {
        resp_cmd_name = "Environment: Control_Mute";
        obj_paras = cJSON_GetObjectItem(obj_root, "Paras");
        if (NULL == obj_paras)
        {
            cmdret = -3;
            goto EXIT_OBJPARAS;
        }
        obj_para = cJSON_GetObjectItem(obj_paras, "Mute");
        if (NULL == obj_para)
        {
            cmdret = -4;
            goto EXIT_OBJPARA;
        }
        if (0 == strcmp(cJSON_GetStringValue(obj_para), "ON"))
        {
            g_app_cb.beep_mute = 1;
            Buzzer_Deactivate(BUZ_SRC_MPU_AUTO);   // 立即停掉正在响的自动报警
            printf("[MUTE] 震动自动报警已屏蔽\r\n");
        }
        else if (0 == strcmp(cJSON_GetStringValue(obj_para), "OFF"))
        {
            g_app_cb.beep_mute = 0;
            printf("[MUTE] 震动自动报警已恢复\r\n");
        }
    }

    cmdret = 0;

EXIT_OBJPARA:
EXIT_OBJPARAS:
EXIT_CMDOBJ:
    cJSON_Delete(obj_root);
EXIT_JSONPARSE:
    cmdresp.paras = NULL;
    cmdresp.request_id = cmd->request_id;
    cmdresp.ret_code = cmdret;
    cmdresp.ret_name = (char *)resp_cmd_name;
    oc_mqtt_profile_cmdresp(USERNAME, &cmdresp);
    return;
}

/************************ WiFi自动配网逻辑 ************************/
int Wifi_Connect_Auto(void)
{
    int ret;
    if (ssd[0] != '\0' && secret[0] != '\0')
    {
        printf("[WIFI] 使用NFC存储WiFi SSID:%s\r\n", ssd);
        ret = WifiConnect((char *)ssd, (char *)secret);
        if (ret == 0)
            return 0;
    }
    printf("[WIFI] NFC无有效WiFi，切换内置2.4G热点\r\n");
    memset(ssd, 0, sizeof(ssd));
    memset(secret, 0, sizeof(secret));
    strncpy((char *)ssd, WIFI_SSID_MANUAL, NFC_STORE_BUF_LEN - 1);
    strncpy((char *)secret, WIFI_PWD_MANUAL, NFC_STORE_BUF_LEN - 1);
    ret = WifiConnect((char *)ssd, (char *)secret);
    return ret;
}

/************************ 主线程 WiFi+MQTT消息分发 ************************/
static int Task_Main(void)
{
    app_msg_t *app_msg = NULL;
    osDelay(3000);
    osMutexAcquire(mutex_id, osWaitForever);

    int wifi_ret = Wifi_Connect_Auto();
    if (wifi_ret == 0)
    {
        snprintf((char *)displayBuff, sizeof(displayBuff), "WIFI CONNECT OK");
        printf("[WIFI] WiFi连接成功\r\n");
    }
    else
    {
        snprintf((char *)displayBuff, sizeof(displayBuff), "WIFI CONNECT FAIL");
        printf("[WIFI] WiFi连接失败\r\n");
    }

    SSD1306_CLS();
    SSD1306_ShowStr(0, 2, (uint8_t *)displayBuff, 16);
    osDelay(1000);
    SSD1306_CLS();

    device_info_init(CLIENT_ID, USERNAME, PASSWORD);
    if (oc_mqtt_init() != 0)
    {
        printf("[MQTT] MQTT连接华为云失败\r\n");
    }
    else
    {
        printf("[MQTT] MQTT连接华为云成功\r\n");
    }
    oc_set_cmd_rsp_cb(oc_cmd_rsp_cb);
    osDelay(3000);
    osMutexRelease(mutex_id);

    while (1)
    {
        app_msg = NULL;
        if (osMessageQueueGet(mid_MsgQueue, &app_msg, NULL, osWaitForever) == osOK && app_msg != NULL)
        {
            switch (app_msg->msg_type)
            {
            case en_msg_cmd:
                deal_cmd_msg(&app_msg->msg.cmd);
                osMutexAcquire(mutex_id, osWaitForever);
                if (app_msg_down != NULL)
                {
                    free(app_msg_down);
                    app_msg_down = NULL;
                }
                if (app_msg_request_id != NULL)
                {
                    free(app_msg_request_id);
                    app_msg_request_id = NULL;
                }
                osMutexRelease(mutex_id);
                break;
            case en_msg_report:
                deal_report_msg(&app_msg->msg.report);
                free(app_msg);
                break;
            default:
                free(app_msg);
                break;
            }
        }
        osDelay(100);
    }
    return 0;
}

/************************ GPS NMEA解析（UART2，9600，由Peripheral_Init完成初始化） ************************/
static void GPS_Parameters(void)
{
    int len = IoTUartRead(HI_UART_IDX_2, g_gps_buf, UART_GPS_BUF_SIZE - 1);
    if (len <= 0)
    {
        return;
    }
    g_gps_buf[len] = '\0';

    // 兼容 $GPRMC / $GNRMC
    char *rmc = strstr((char *)g_gps_buf, "RMC");
    if (rmc == NULL)
    {
        memset(g_gps_buf, 0, UART_GPS_BUF_SIZE);
        return;
    }

    // 截取到本行结束
    char *eol = strstr(rmc, "\r\n");
    if (eol != NULL)
        *eol = '\0';

    // $xxRMC,time,status,lat,N,lon,E,speed,course,date,mv,mvE,*cs
    char *p_head   = strtok(rmc, ",");
    char *p_time   = strtok(NULL, ",");
    char *p_status = strtok(NULL, ",");
    char *p_lat    = strtok(NULL, ",");
    char *p_ns     = strtok(NULL, ",");
    char *p_lon    = strtok(NULL, ",");
    char *p_ew     = strtok(NULL, ",");
    (void)p_head;
    (void)p_time;
    if (p_status == NULL || p_lat == NULL || p_ns == NULL ||
        p_lon == NULL || p_ew == NULL)
    {
        memset(g_gps_buf, 0, UART_GPS_BUF_SIZE);
        return;
    }

    // 非有效定位：保留上一次有效值，不覆盖
    if (*p_status != 'A')
    {
        memset(g_gps_buf, 0, UART_GPS_BUF_SIZE);
        return;
    }

    double lat = atof(p_lat); // ddmm.mmmm
    double lon = atof(p_lon); // dddmm.mmmm
    int lat_deg = (int)(lat / 100);
    int lon_deg = (int)(lon / 100);
    double lat_min = lat - lat_deg * 100;
    double lon_min = lon - lon_deg * 100;

    osMutexAcquire(gps_mutex_id, osWaitForever);
    g_gps.lat_deg = lat_deg;
    g_gps.lat_min = lat_min;
    g_gps.lon_deg = lon_deg;
    g_gps.lon_min = lon_min;
    g_gps.valid = 1;
    g_gps.northern = (*p_ns == 'N') ? 1 : 0;
    g_gps.east = (*p_ew == 'E') ? 1 : 0;
    osMutexRelease(gps_mutex_id);

    printf("[GPS] %c%d°%.4f'  %c%d°%.4f'\n",
           g_gps.northern ? 'N' : 'S', g_gps.lat_deg, g_gps.lat_min,
           g_gps.east ? 'E' : 'W', g_gps.lon_deg, g_gps.lon_min);

    memset(g_gps_buf, 0, UART_GPS_BUF_SIZE);
}

static int Task_GPS(void)
{
    osDelay(5000); // 等UART2/外设稳定后再开始读
    while (1)
    {
        GPS_Parameters();
        osDelay(GPS_TASK_DELAY_MS);
    }
    return 0;
}

/************************ 传感器采集线程 ************************/
static int Task_Sensor(void)
{
    while (1)
    {
        app_msg_t *app_msg_up = malloc(sizeof(app_msg_t));
        if (app_msg_up == NULL)
        {
            printf("[ERROR] 传感器消息内存分配失败\r\n");
            osDelay(2000);
            continue;
        }
        SHT20_ReadData(&temperature, &humidity);
        AP3216C_ReadData(&ir, &als, &ps);

        app_msg_up->msg_type = en_msg_report;
        app_msg_up->msg.report.temp = (int)temperature;
        app_msg_up->msg.report.hum = (int)humidity;
        app_msg_up->msg.report.lum = ps;

        // 从GPS模块取实时坐标（无效定位时上报0.0）
        osMutexAcquire(gps_mutex_id, osWaitForever);
        if (g_gps.valid)
        {
            double lat_dd = g_gps.lat_deg + g_gps.lat_min / 60.0;
            double lon_dd = g_gps.lon_deg + g_gps.lon_min / 60.0;
            snprintf(app_msg_up->msg.report.Latitude, 16, "%.6f,%c",
                     lat_dd, g_gps.northern ? 'N' : 'S');
            snprintf(app_msg_up->msg.report.Longitude, 16, "%.6f,%c",
                     lon_dd, g_gps.east ? 'E' : 'W');
        }
        else
        {
            strcpy(app_msg_up->msg.report.Longitude, "0.0,E");
            strcpy(app_msg_up->msg.report.Latitude, "0.0,N");
        }
        osMutexRelease(gps_mutex_id);

        printf("[SENSOR] 温度:%d℃ 湿度:%d%% 光照:%d\r\n",
               app_msg_up->msg.report.temp,
               app_msg_up->msg.report.hum,
               app_msg_up->msg.report.lum);

        osMessageQueuePut(mid_MsgQueue, &app_msg_up, 0U, osWaitForever);
        osDelay(10000);
    }
    return 0;
}

/************************ MPU6050线程（上电锁定+双重保险） ************************/
static int Task_Mpu(void)
{
    osDelay(POWER_ON_LOCK_MS); // 等上电锁定结束再启动MPU
    Mpu6050_Init();

    int16_t mpu[7];                  // Mpu6050_Measure_Sh 一次写7个int16，必须用数组承接
    int16_t ax, ay, az;
    int16_t ax_old = 0, ay_old = 0, az_old = 0;
    int move_diff = 0;
    uint8_t shake_count = 0;       // 去抖计数：连续超阈值的次数
    uint8_t shaking = 0;
    uint32_t shake_last_tick = 0;  // 最近一次检测到震动的时间

    // 先采样10次建立基准
    for (int i = 0; i < 10; i++)
    {
        Mpu6050_Measure_Sh(mpu);
        ax = mpu[0]; ay = mpu[1]; az = mpu[2];
        ax_old = ax;
        ay_old = ay;
        az_old = az;
        osDelay(50);
    }

    // 解除上电锁定，再强制关一次蜂鸣
    g_app_cb.power_on_lock = 0;
    Buzzer_Set(0);
    printf("[MPU] 上电锁定解除，进入检测模式\r\n");

    while (1)
    {
        Mpu6050_Measure_Sh(mpu);
        ax = mpu[0]; ay = mpu[1]; az = mpu[2];
        move_diff = abs(ax - ax_old) + abs(ay - ay_old) + abs(az - az_old);
        ax_old = ax; ay_old = ay; az_old = az;

        uint32_t now = osKernelGetTickCount();

        // 去抖：连续 SHAKE_DEBOUNCE_N 次超阈值才算"正在震动"
        if (move_diff > MPU_MOVE_THRESHOLD)
        {
            if (shake_count < 255)
                shake_count++;
            shake_last_tick = now;   // 任何一次超阈值都刷新，持续震动时不会触发静置超时
        }
        else
        {
            shake_count = 0;
        }
        shaking = (shake_count >= SHAKE_DEBOUNCE_N) ? 1 : 0;

        // 自动报警开启：正在震动 + 未锁定 + 未静音 + 远程未占用 + 当前非自动报警
        if (shaking && (g_app_cb.power_on_lock == 0) && (g_app_cb.beep_mute == 0) &&
            (g_app_cb.buz_source != BUZ_SRC_REMOTE) && (g_app_cb.buz_source != BUZ_SRC_MPU_AUTO))
        {
            Buzzer_Activate(BUZ_SRC_MPU_AUTO);
            printf("[ALARM] 震动报警开启\r\n");
        }

        // 自动报警关闭：静置超过 MOVE_ALARM_DELAY_MS（用int32_t差值防tick回卷）
        if ((g_app_cb.buz_source == BUZ_SRC_MPU_AUTO) &&
            ((int32_t)(now - shake_last_tick) > MOVE_ALARM_DELAY_MS))
        {
            Buzzer_Deactivate(BUZ_SRC_MPU_AUTO);
            printf("[ALARM] 静置超时，蜂鸣关闭\r\n");
        }
        osDelay(100);
    }
    return 0;
}

/************************ OLED显示线程 ************************/
static void Task_Disp(void)
{
    osDelay(100);
    SSD1306_CLS();
    while (1)
    {
        SSD1306_CLS();
        snprintf((char *)displayBuff, sizeof(displayBuff), "T:%dC H:%d%%", (int)temperature, (int)humidity);
        SSD1306_ShowStr(0, 0, displayBuff, 16);
        snprintf((char *)displayBuff, sizeof(displayBuff), "LOCK:%s", g_app_cb.motor_lock ? "LOCKED" : "UNLOCK");
        SSD1306_ShowStr(0, 16, displayBuff, 16);
        snprintf((char *)displayBuff, sizeof(displayBuff), "MOVE_ALARM:%s", Buzzer_IsActive() ? "ON" : "OFF");
        SSD1306_ShowStr(0, 32, displayBuff, 16);

        // 上电锁定超时兜底：即使Task_Mpu异常，锁定也能自动解除
        if (g_app_cb.power_on_lock &&
            ((int32_t)osKernelGetTickCount() > (int32_t)(POWER_ON_LOCK_MS + 1000)))
        {
            g_app_cb.power_on_lock = 0;
            printf("[INIT] 上电锁定超时兜底解除\r\n");
        }

        osDelay(1000);
    }
}

/************************ NFC线程 ************************/
void Task_NFC(void)
{
    osMutexAcquire(mutex_id, osWaitForever);
    uint8_t ndefLen = 0;
    uint8_t ndef_Header = 0;
    nfc_Init();
    osDelay(3000);

    if (NT3HReadHeaderNfc(&ndefLen, &ndef_Header) == 0)
    {
        printf("[NFC] 未检测到NFC卡片\r\n");
        memset(ssd, 0, sizeof(ssd));
        memset(secret, 0, sizeof(secret));
        osMutexRelease(mutex_id);
        return;
    }
    printf("[NFC] NT3H无读缓存，跳过NFC配网\r\n");
    memset(ssd, 0, sizeof(ssd));
    memset(secret, 0, sizeof(secret));
    osMutexRelease(mutex_id);
}

/************************ 应用初始化入口（核心：先关蜂鸣，再初始化外设） ************************/
static void Experiment_Stage3(void)
{
    mid_MsgQueue = osMessageQueueNew(MSGQUEUE_OBJECTS, sizeof(app_msg_t *), NULL);
    if (mid_MsgQueue == NULL)
        printf("[INIT] 消息队列创建失败\r\n");
    mutex_id = osMutexNew(NULL);
    if (mutex_id == NULL)
        printf("[INIT] 互斥锁创建失败\r\n");
    gps_mutex_id = osMutexNew(NULL);
    if (gps_mutex_id == NULL)
        printf("[INIT] GPS互斥锁创建失败\r\n");

    // 第一次：上电先拉一次关闭电平（蜂鸣器在GPIO_0，低电平触发，拉高=关）
    hi_io_set_func(IO_BUZZER, HI_IO_FUNC_GPIO_0_GPIO);
    IoTGpioInit(IO_BUZZER);
    IoTGpioSetDir(IO_BUZZER, IOT_GPIO_DIR_OUT);
    Buzzer_Set(0);
    g_app_cb.buz_source = BUZ_SRC_NONE;
    g_app_cb.beep_mute = 0;
    g_app_cb.power_on_lock = 1;

    // 初始化其他外设（这一步可能会覆盖蜂鸣引脚配置）
    Peripheral_Init();
    SSD1306_CLS();
    nfc_Init();

    // ========== 关键：外设初始化后，重新复位蜂鸣引脚复用 ==========
    hi_io_set_func(IO_BUZZER, HI_IO_FUNC_GPIO_0_GPIO);
    IoTGpioSetDir(IO_BUZZER, IOT_GPIO_DIR_OUT);
    Buzzer_Set(0);

    // 继电器引脚初始化（继电器在GPIO_1，高电平触发，拉低=断开）
    hi_io_set_func(IO_MOTOR_RGB_RED, HI_IO_FUNC_GPIO_1_GPIO);
    IoTGpioInit(IO_MOTOR_RGB_RED);
    IoTGpioSetDir(IO_MOTOR_RGB_RED, IOT_GPIO_DIR_OUT);
    Lock_RedLight_Set(0);

    // 下面线程创建代码保持不变
    osThreadAttr_t attr;
    memset(&attr, 0, sizeof(attr));

    attr.name = "Task_Main";
    attr.stack_size = 10240;
    attr.priority = 23;
    osThreadNew((osThreadFunc_t)Task_Main, NULL, &attr);

    attr.name = "Task_Sensor";
    attr.stack_size = 4096;
    attr.priority = 24;
    osThreadNew((osThreadFunc_t)Task_Sensor, NULL, &attr);

    attr.name = "Task_Mpu";
    attr.stack_size = 2048;
    attr.priority = 25;
    osThreadNew((void *)Task_Mpu, NULL, &attr);

    attr.name = "Task_Disp";
    attr.stack_size = 2048;
    attr.priority = 25;
    osThreadNew((void *)Task_Disp, NULL, &attr);

    attr.name = "Task_NFC";
    attr.stack_size = 2048;
    attr.priority = 25;
    osThreadNew((void *)Task_NFC, NULL, &attr);

    attr.name = "Task_GPS";
    attr.stack_size = 4096;
    attr.priority = 25;
    osThreadNew((void *)Task_GPS, NULL, &attr);
}

APP_FEATURE_INIT(Experiment_Stage3);

/*Hi3861 连接 WiFi 热点接入互联网，
通过设备三元组鉴权，与华为云 IoTDA 完成身份认证并建立 MQTT 通信连接。
通过上行 Topic 定时上传传感器、设备状态数据；设备订阅下行命令 Topic，
接收云端下发控制指令，解析后驱动蜂鸣器、继电器等外设，实现双向物联网通信。
Topic 是 MQTT 消息通道*/