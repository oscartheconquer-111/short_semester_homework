/*
 * Copyright (c) 2020-2022 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include "ohos_init.h"
#include "cmsis_os2.h"
#include "Peripheral.h"
#include "hal_bsp_sht20.h"
#include "hal_bsp_log.h"
#include "hal_bsp_ap3216c.h"
#include "hal_bsp_ssd1306.h"
#include "nfc.h"
#include "iot_gpio.h"
#include "hi_io.h"
#include "iot_errno.h"
#include "iot_i2c.h"
#include "hi_i2c.h"
#include "hi_adc.h"

#include "hal_bsp_nfc.h"
#include "hal_bsp_log.h"

#include "config.h"
#include "mpu6050.h"

uint8_t displayBuff_0[20] = {0};
uint8_t displayBuff_1[20] = {0};
uint8_t displayBuff_2[20] = {0};
uint8_t displayBuff_3[20] = {0};

osSemaphoreId_t sem1;//定义信号量

float temperature = 0;//温度数据
float humidity = 0;//湿度数据

uint16_t ir = 0;//红外
uint16_t als = 0;//光照
uint16_t ps = 0;//接近

hi_s16 mpu_dates[7];
hi_u8 mpu_ds[14] = {0};
hi_u8 mpu_ln = 14;

#define IoT_KEY2_GPIO_13        13

//ADC读取电压函数补全
float Get_Voltage()
{
    unsigned int ret;
    unsigned short data;
    ret = hi_adc_read(HI_ADC_CHANNEL_6,&data,HI_ADC_EQU_MODEL_8,HI_ADC_CUR_BAIS_DEFAULT,0xff);
    if(ret != IOT_SUCCESS){
        printf("ADC Read Fail\n");
        return 0;
    }
    return (float)data * 1.8 * 4 / 4096.0;
}

//任务1：外设初始化、清屏、释放信号量、采集全部传感器数据存入全局变量
static void Stage2_Task1(void)
{
    float Voltage;
    //外设初始化
    Peripheral_Init();
    hi_io_set_pull(IoT_KEY2_GPIO_13,HI_IO_PULL_UP);
    SSD1306_Init();
    SSD1306_CLS(); // OLED清屏
    //I2C引脚初始化MPU6050
    hi_io_set_func(HI_IO_NAME_GPIO_10, HI_IO_FUNC_GPIO_10_I2C0_SDA);
    hi_io_set_func(HI_IO_NAME_GPIO_9, HI_IO_FUNC_GPIO_9_I2C0_SCL);
    hi_i2c_init(HI_I2C_IDX_0, 400000);
    Mpu6050_Init();
    SHT20_Init();
    AP3216C_Init();

    while(1){
        //释放信号量，通知任务2刷新OLED
        osSemaphoreRelease(sem1);

        //1.读取ADC电压
        Voltage = Get_Voltage();
        sprintf((char*)displayBuff_0,"Volt:%.2fV",Voltage);

        //2.读取SHT20温湿度
        SHT20_ReadData(&temperature,&humidity);
        sprintf((char*)displayBuff_1,"T:%.2fC H:%.2f",temperature,humidity);

        //3.读取AP3216C光照红外接近
        AP3216C_ReadData(&ir,&als,&ps);
        sprintf((char*)displayBuff_2,"ALS:%d IR:%d PS:%d",als,ir,ps);

        //4.MPU6050六轴数据采集
        Mpu6050_Measure_By(mpu_ds, mpu_ln);
        Mpu6050_Measure_Sh(mpu_dates);
        sprintf((char*)displayBuff_3,"AX:%d AY:%d AZ:%d",mpu_dates[0],mpu_dates[1],mpu_dates[2]);

        osDelay(1000); //1秒采集一次
    }
}

//任务2：阻塞3s后等待信号量，OLED显示全部传感器数据
static void Stage2_Task2(void)
{
    sleep(3); //启动阻塞3秒
    SSD1306_CLS();
    while(1){
        //等待任务1释放的信号量
        osSemaphoreAcquire(sem1,osWaitForever);

        //逐行OLED打印缓存数据
        SSD1306_ShowStr(0,0,displayBuff_0,16);
        SSD1306_ShowStr(0,1,displayBuff_1,16);
        SSD1306_ShowStr(0,2,displayBuff_2,16);
        SSD1306_ShowStr(0,3,displayBuff_3,16);
    }
}

//任务3：阻塞1s，NFC初始化、读取卡片并解析账号密码
static void Stage2_Task3(void)
{
    uint8_t ndefLen = 0;//ndef包长度
    uint8_t ndef_Header = 0;
    uint8_t ssd[20]={0};
    uint8_t secret[20]={0};
    uint8_t Keep_Ssd_Flag = 0;
    uint8_t Keep_Sec_Flag = 0;
    uint8_t Keep_Ssd_long = 0;
    uint8_t Keep_Sec_long = 0;

    sleep(1); //启动阻塞1秒

    //NFC初始化
    if(nfc_Init() != true){
        printf("nfc_Init Failed\n");
        return;
    }
    sleep(3);

    //读取NFC包头，获取数据包总长
    if(NT3HReadHeaderNfc(&ndefLen,&ndef_Header) == 0 ){
        printf("NT3HReadHeaderNfc Failed\n");
        return ;
    }
    ndefLen += NDEF_HEADER_SIZE; //加上头部字节

    printf("ndefLen=%d\n",ndefLen);
    //动态申请缓冲区
    uint8_t *ndefBuff = (uint8_t*)malloc(ndefLen+1);
    if(ndefBuff == NULL){
        printf("ndefBuff malloc Falied!\n");
        return;
    }
    //读取完整NFC数据包
    if(get_NDEFDataPackage(ndefBuff,ndefLen) != 0){
        printf("get_NDEFDataPackage Failed\n");
        free(ndefBuff);
        return;
    }
    printf("ndefBuff:%s\n",ndefBuff);

    //定位'n'下标（账号起始）
    for(size_t i = 0; i < ndefLen; i++){
        if(0x6e == ndefBuff[i] ){
            Keep_Ssd_Flag = i + 1;
            break;
        }
    }
    //定位','下标（密码起始）
    for(size_t i = 0; i < ndefLen; i++){
        if(0x2c == ndefBuff[i] ){
            Keep_Sec_Flag = i + 1;
            break;
        }
    }
    //计算账号、密码长度
    Keep_Ssd_long = Keep_Sec_Flag - Keep_Ssd_Flag - 1;
    Keep_Sec_long = ndefLen - Keep_Sec_Flag;

    //拷贝账号
    for(size_t i = 0; i < Keep_Ssd_long; i++){
        ssd[i] = ndefBuff[i + Keep_Ssd_Flag];
    }
    //拷贝密码
    for(size_t i = 0; i < Keep_Sec_long; i++){
        secret[i] = ndefBuff[i + Keep_Sec_Flag];
    }

    free(ndefBuff);
    printf("\nNFC解析结果：\n");
    printf("账号：%s\n",ssd);
    printf("密码：%s\n",secret);

    while(1){
        sleep(1); //线程常驻阻塞
    }
}

//实验入口：创建3个任务、初始化信号量
static void Experiment_Stage2(void)
{
    osThreadAttr_t attr;
    attr.attr_bits = 0U;
    attr.cb_mem = NULL;
    attr.cb_size = 0U;
    attr.stack_mem = NULL;
    attr.stack_size = 1024 * 4;

    attr.name = "Stage2_Task1";
    attr.priority = 25;
    if(osThreadNew((osThreadFunc_t)Stage2_Task1,NULL,&attr) == NULL){
        printf("Falied to create Stage2_Task1!\n");
    }

    attr.name = "Stage2_Task2";
    attr.priority = 25;
    if(osThreadNew((osThreadFunc_t)Stage2_Task2,NULL,&attr) == NULL){
        printf("Falied to create Stage2_Task2!\n");
    }

    attr.name = "Stage2_Task3";
    attr.priority = 25;
    if(osThreadNew((osThreadFunc_t)Stage2_Task3,NULL,&attr) == NULL){
        printf("Falied to create Stage2_Task3!\n");
    }

    sem1 = osSemaphoreNew(4,0,NULL);//信号量最大4，初始0
    if(sem1 == NULL){
        printf("Falied to create Semaphore1!\n");
    }
}

APP_FEATURE_INIT(Experiment_Stage2);
