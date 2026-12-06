/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.h
  * @brief          : Header for main.c file.
  *                   This file contains the common defines of the application.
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

/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/
#include "stm32u5xx_hal.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Exported types ------------------------------------------------------------*/
/* USER CODE BEGIN ET */

/* USER CODE END ET */

/* Exported constants --------------------------------------------------------*/
/* USER CODE BEGIN EC */

/* USER CODE END EC */

/* Exported macro ------------------------------------------------------------*/
/* USER CODE BEGIN EM */

/* USER CODE END EM */

/* Exported functions prototypes ---------------------------------------------*/
void Error_Handler(void);

/* USER CODE BEGIN EFP */

/* USER CODE END EFP */

/* Private defines -----------------------------------------------------------*/
#define Alive_LED_Pin GPIO_PIN_13
#define Alive_LED_GPIO_Port GPIOC
#define K3_Pin GPIO_PIN_14
#define K3_GPIO_Port GPIOC
#define K3_EXTI_IRQn EXTI14_IRQn
#define K4_Pin GPIO_PIN_15
#define K4_GPIO_Port GPIOC
#define K4_EXTI_IRQn EXTI15_IRQn
#define K1_Pin GPIO_PIN_0
#define K1_GPIO_Port GPIOA
#define K1_EXTI_IRQn EXTI0_IRQn
#define K2_Pin GPIO_PIN_1
#define K2_GPIO_Port GPIOA
#define K2_EXTI_IRQn EXTI1_IRQn
#define SD_PWR_Pin GPIO_PIN_4
#define SD_PWR_GPIO_Port GPIOA
#define HAT_SCK_Pin GPIO_PIN_5
#define HAT_SCK_GPIO_Port GPIOA
#define BUZZER_P_Pin GPIO_PIN_6
#define BUZZER_P_GPIO_Port GPIOA
#define HAT_MOSI_Pin GPIO_PIN_7
#define HAT_MOSI_GPIO_Port GPIOA
#define GNSS_EN_Pin GPIO_PIN_0
#define GNSS_EN_GPIO_Port GPIOB
#define V_MAIN_BAT_Pin GPIO_PIN_1
#define V_MAIN_BAT_GPIO_Port GPIOB
#define EINK_BUSY_Pin GPIO_PIN_2
#define EINK_BUSY_GPIO_Port GPIOB
#define Detect_SD_Pin GPIO_PIN_10
#define Detect_SD_GPIO_Port GPIOB
#define SD_CS_Pin GPIO_PIN_12
#define SD_CS_GPIO_Port GPIOB
#define SD_SCK_Pin GPIO_PIN_13
#define SD_SCK_GPIO_Port GPIOB
#define SD_MISO_Pin GPIO_PIN_14
#define SD_MISO_GPIO_Port GPIOB
#define SD_MOSI_Pin GPIO_PIN_15
#define SD_MOSI_GPIO_Port GPIOB
#define PWR_SRC_Pin GPIO_PIN_8
#define PWR_SRC_GPIO_Port GPIOA
#define PWR_SRC_EXTI_IRQn EXTI8_IRQn
#define GNSS_PWR_Pin GPIO_PIN_5
#define GNSS_PWR_GPIO_Port GPIOB
#define BUZZER_N_Pin GPIO_PIN_6
#define BUZZER_N_GPIO_Port GPIOB
#define EINK_CS_Pin GPIO_PIN_7
#define EINK_CS_GPIO_Port GPIOB
#define EINK_DC_Pin GPIO_PIN_8
#define EINK_DC_GPIO_Port GPIOB
#define EINK_RST_Pin GPIO_PIN_9
#define EINK_RST_GPIO_Port GPIOB

/* USER CODE BEGIN Private defines */

/* USER CODE END Private defines */

#ifdef __cplusplus
}
#endif

#endif /* __MAIN_H */
