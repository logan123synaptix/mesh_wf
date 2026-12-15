/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "hash.h"
#include "i2c.h"
#include "icache.h"
#include "iwdg.h"
#include "usart.h"
#include "rng.h"
#include "rtc.h"
#include "spi.h"
#include "tim.h"
#include "usb.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "app.h"

/* TEMPORARY test code (socket probe): 1 = built in, 0 = nothing of it is compiled. Remove it after the test. */
#define SOCKPROBE_ENABLE      1
#define SOCKPROBE_NEED_MQTT   1       /* 1: query only after MQTT is connected; 0: only after the Wi-Fi has an IP */
#define SOCKPROBE_SETTLE_MS   10000U  /* conditions must hold this long before the first query */
#define SOCKPROBE_PERIOD_MS   10000U  /* between two queries */
#define SOCKPROBE_ROUNDS      3U
#define SOCKPROBE_LINKS       5U      /* W61_NET_MAX_CONNECTIONS of the module driver */

#if SOCKPROBE_ENABLE
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "splc_log.h"
#include "splc_wifi_port.h"
#include "st67_mqtt.h"
#include "w6x_api.h"
#endif
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

/* USER CODE BEGIN PV */

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
void PeriphCommonClock_Config(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

#if SOCKPROBE_ENABLE
/*
 * TEMPORARY socket probe. Question: does the module's MQTT client use one of its 5 connections?
 * What it does: once the Wi-Fi has an IP (and MQTT is connected when SOCKPROBE_NEED_MQTT = 1) it asks the
 * module for each link 0..4 (AT+CIPSTATE? through W6X_Net_GetConnectionStatus) and logs what it gets. A link
 * with a remote or local port other than 0 is in use. It opens no socket and sends nothing.
 * Read the log lines tagged SPROBE. Run it twice and compare: MQTT up, then MQTT off (broker not deployed).
 * NOT built or run yet: it is a test aid, not part of the firmware.
 */
static const char *SPROBE = "SPROBE";

static void sockprobe_query(const char *label)
{
    unsigned used = 0U;

    for (uint8_t link = 0U; link < SOCKPROBE_LINKS; link++) {
        uint8_t  proto = 0U, type = 0U;
        uint32_t rip = 0U, rport = 0U, lport = 0U;
        const W6X_Status_t st = W6X_Net_GetConnectionStatus(link, &proto, &rip, &rport, &lport, &type);

        if (st != W6X_STATUS_OK) {
            log_warn(SPROBE, "%s link %u: query failed (%d)", label, (unsigned)link, (int)st);
            continue;
        }
        const bool in_use = (rport != 0U) || (lport != 0U);
        const uint8_t *b = (const uint8_t *)&rip;   /* byte order of the address is not verified: raw value is logged too */
        if (in_use) {
            used++;
        }
        log_warn(SPROBE, "%s link %u: %s proto=%u type=%u (0 client, 1 server) remote=%u.%u.%u.%u:%u local_port=%u raw=0x%08lX",
                 label, (unsigned)link, in_use ? "IN USE" : "free", (unsigned)proto, (unsigned)type,
                 (unsigned)b[0], (unsigned)b[1], (unsigned)b[2], (unsigned)b[3],
                 (unsigned)rport, (unsigned)lport, (unsigned long)rip);
    }
    log_warn(SPROBE, "%s: %u of %u links in use", label, used, (unsigned)SOCKPROBE_LINKS);
}

typedef enum { SP_WAIT = 0, SP_ROUNDS, SP_DONE } sockprobe_state_t;

static void sockprobe_step(void)
{
    static sockprobe_state_t state = SP_WAIT;
    static uint32_t t0 = 0U, last_log = 0U;
    static uint8_t  round = 0U;
    const uint32_t  now = HAL_GetTick();

    if (state == SP_WAIT) {
        const bool ip   = splc_wifi_port_has_ip();
        const bool mqtt = st67_mqtt_is_connected();
#if SOCKPROBE_NEED_MQTT
        const bool ready = ip && mqtt;
#else
        const bool ready = ip;
#endif
        if (!ready) {
            t0 = now;                                  /* the settle time restarts */
            if ((uint32_t)(now - last_log) >= 5000U) {
                last_log = now;
                log_warn(SPROBE, "waiting: ip=%d mqtt=%d", (int)ip, (int)mqtt);
            }
        } else if ((uint32_t)(now - t0) >= SOCKPROBE_SETTLE_MS) {
            log_warn(SPROBE, "conditions met (ip=%d mqtt=%d), querying", (int)ip, (int)mqtt);
            t0 = now - SOCKPROBE_PERIOD_MS;            /* first query on the next lines */
            state = SP_ROUNDS;
        }
    }
    if (state == SP_ROUNDS && (uint32_t)(now - t0) >= SOCKPROBE_PERIOD_MS) {
        char label[24];
        t0 = now;
        round++;
        (void)snprintf(label, sizeof label, "round %u", (unsigned)round);
        sockprobe_query(label);
        if (round >= SOCKPROBE_ROUNDS) {
            log_warn(SPROBE, "done");
            state = SP_DONE;
        }
    }
}
#endif /* SOCKPROBE_ENABLE */

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* Configure the peripherals common clocks */
  PeriphCommonClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_ICACHE_Init();
  MX_LPUART1_UART_Init();
  MX_USART1_UART_Init();
  MX_TIM1_Init();
  MX_TIM2_Init();
  MX_TIM3_Init();
  MX_TIM4_Init();
  MX_TIM5_Init();
  MX_USB_PCD_Init();
  MX_RTC_Init();
  MX_I2C1_Init();
  MX_SPI1_Init();
  MX_USART2_UART_Init();
  MX_IWDG_Init();
  MX_HASH_Init();
  MX_RNG_Init();
  /* USER CODE BEGIN 2 */
  app_init();
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    app_run();
#if SOCKPROBE_ENABLE
    sockprobe_step();   /* AFTER app_run(): Wi-Fi, MQTT, HTTP and Modbus TCP all live inside app_run() */
#endif
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE0);

  while(!__HAL_PWR_GET_FLAG(PWR_FLAG_VOSRDY)) {}

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI48|RCC_OSCILLATORTYPE_HSI
                              |RCC_OSCILLATORTYPE_LSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSIDiv = RCC_HSI_DIV1;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.LSIState = RCC_LSI_ON;
  RCC_OscInitStruct.HSI48State = RCC_HSI48_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLL1_SOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLM = 4;
  RCC_OscInitStruct.PLL.PLLN = 31;
  RCC_OscInitStruct.PLL.PLLP = 2;
  RCC_OscInitStruct.PLL.PLLQ = 3;
  RCC_OscInitStruct.PLL.PLLR = 2;
  RCC_OscInitStruct.PLL.PLLRGE = RCC_PLL1_VCIRANGE_3;
  RCC_OscInitStruct.PLL.PLLVCOSEL = RCC_PLL1_VCORANGE_WIDE;
  RCC_OscInitStruct.PLL.PLLFRACN = 2048;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2
                              |RCC_CLOCKTYPE_PCLK3;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB3CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure the programming delay
  */
  __HAL_FLASH_SET_PROGRAM_DELAY(FLASH_PROGRAMMING_DELAY_2);
}

/**
  * @brief Peripherals Common Clock Configuration
  * @retval None
  */
void PeriphCommonClock_Config(void)
{
  RCC_PeriphCLKInitTypeDef PeriphClkInitStruct = {0};

  /** Initializes the peripherals clock
  */
  PeriphClkInitStruct.PeriphClockSelection = RCC_PERIPHCLK_CKPER;
  PeriphClkInitStruct.CkperClockSelection = RCC_CLKPSOURCE_HSI;
  if (HAL_RCCEx_PeriphCLKConfig(&PeriphClkInitStruct) != HAL_OK)
  {
    Error_Handler();
  }
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  Period elapsed callback in non blocking mode
  * @note   This function is called  when TIM6 interrupt took place, inside
  * HAL_TIM_IRQHandler(). It makes a direct call to HAL_IncTick() to increment
  * a global variable "uwTick" used as application time base.
  * @param  htim : TIM handle
  * @retval None
  */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
  /* USER CODE BEGIN Callback 0 */

  /* USER CODE END Callback 0 */
  if (htim->Instance == TIM6)
  {
    HAL_IncTick();
  }
  /* USER CODE BEGIN Callback 1 */

  /* USER CODE END Callback 1 */
}

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */