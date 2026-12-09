#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define LED_PWM_MAX_DUTY 1023
#define LED_MAX_BRIGHTNESS 254

esp_err_t led_driver_init(void);
esp_err_t led_driver_set_state(bool power, uint8_t brightness);
esp_err_t led_driver_set_power(bool power);
esp_err_t led_driver_set_brightness(uint8_t brightness);
