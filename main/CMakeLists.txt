idf_component_register(SRCS "led_dimmer.c"
                            "led_driver.c"
                       PRIV_INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_driver_ledc
                                     esp_driver_gpio
                                     nvs_flash
                                     esp_timer
                                     vfs)
