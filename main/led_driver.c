#include "led_driver.h"

#include <math.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"

#define LED_PWM_GPIO GPIO_NUM_10
#define LED_PWM_FREQUENCY 977
#define LED_PWM_RESOLUTION LEDC_TIMER_10_BIT
#define LED_PWM_MODE LEDC_LOW_SPEED_MODE
#define LED_PWM_TIMER LEDC_TIMER_0
#define LED_PWM_CHANNEL LEDC_CHANNEL_0

#define LED_GAMMA 2.2f

static const char *TAG = "LED_DRIVER";

static bool led_power = false;
static uint8_t led_brightness = LED_MAX_BRIGHTNESS;

static uint16_t brightness_to_duty(uint8_t brightness)
{
    if (brightness == 0) {
        return 0;
    }

    float normalized = (float)brightness / LED_MAX_BRIGHTNESS;
    float corrected = powf(normalized, LED_GAMMA);

    uint16_t duty = (uint16_t)roundf(corrected * LED_PWM_MAX_DUTY);

    return duty > 0 ? duty : 1;
}

esp_err_t led_driver_set_state(bool power, uint8_t brightness)
{
    if (brightness > LED_MAX_BRIGHTNESS) {
        return ESP_ERR_INVALID_ARG;
    }

    uint16_t duty = power
        ? brightness_to_duty(brightness)
        : 0;

    ESP_RETURN_ON_ERROR(
        ledc_set_duty(LED_PWM_MODE, LED_PWM_CHANNEL, duty),
        TAG,
        "Failed to set PWM duty"
    );

    ESP_RETURN_ON_ERROR(
        ledc_update_duty(LED_PWM_MODE, LED_PWM_CHANNEL),
        TAG,
        "Failed to update PWM duty"
    );

    led_power = power;
    led_brightness = brightness;

    ESP_LOGI(TAG, "Power: %s, brightness: %u, duty: %u",
             led_power ? "ON" : "OFF",
             (unsigned)led_brightness,
             (unsigned)duty);

    return ESP_OK;
}

esp_err_t led_driver_init(void)
{
    const ledc_timer_config_t timer_config = {
        .speed_mode = LED_PWM_MODE,
        .timer_num = LED_PWM_TIMER,
        .duty_resolution = LED_PWM_RESOLUTION,
        .freq_hz = LED_PWM_FREQUENCY,
        .clk_cfg = LEDC_AUTO_CLK,
    };

    ESP_RETURN_ON_ERROR(
        ledc_timer_config(&timer_config),
        TAG,
        "Failed to configure PWM timer"
    );

    const ledc_channel_config_t channel_config = {
        .gpio_num = LED_PWM_GPIO,
        .speed_mode = LED_PWM_MODE,
        .channel = LED_PWM_CHANNEL,
        .timer_sel = LED_PWM_TIMER,
        .intr_type = LEDC_INTR_DISABLE,
        .duty = 0,
        .hpoint = 0,
    };

    ESP_RETURN_ON_ERROR(
        ledc_channel_config(&channel_config),
        TAG,
        "Failed to configure PWM channel"
    );

    ESP_LOGI(TAG, "PWM initialized: GPIO %d, %lu Hz",
             LED_PWM_GPIO,
             (unsigned long)ledc_get_freq(LED_PWM_MODE, LED_PWM_TIMER));

    return led_driver_set_state(led_power, led_brightness);
}

esp_err_t led_driver_set_power(bool power)
{
    return led_driver_set_state(power, led_brightness);
}

esp_err_t led_driver_set_brightness(uint8_t brightness)
{
    return led_driver_set_state(led_power, brightness);
}
