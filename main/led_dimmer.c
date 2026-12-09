#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"

#include "esp_zigbee.h"
#include "ezbee/zha.h"
#include "ezbee/aps.h"
#include "ezbee/zcl/zcl_general_cmd.h"

#include "led_dimmer.h"
#include "led_driver.h"

#define ZIGBEE_RETRY_DELAY_US 10000000
#define ZIGBEE_MAX_CHILDREN 10
#define ZIGBEE_STATE_REPORT_DELAY_US 2000000
#define ZIGBEE_STATE_REPORT_RETRY_DELAY_US 5000000
#define ZIGBEE_STATE_REPORT_MAX_ATTEMPTS 3

static const char *TAG = "LED_DIMMER";

static esp_timer_handle_t rejoin_timer;
static esp_timer_handle_t state_report_timer;
static uint8_t retry_mode;
static bool rejoin_pending;
static bool state_report_pending;
static uint8_t state_report_attempts;

/* Timer state is accessed only while the Zigbee stack lock is held. */
static void stop_timer(esp_timer_handle_t timer)
{
    esp_err_t result = esp_timer_stop(timer);
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Timer stop failed: %s", esp_err_to_name(result));
    }
}

static bool restart_timer(esp_timer_handle_t timer, uint64_t delay)
{
    stop_timer(timer);
    esp_err_t result = esp_timer_start_once(timer, delay);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Timer start failed: %s", esp_err_to_name(result));
    }
    return result == ESP_OK;
}

static void schedule_rejoin(uint8_t mode)
{
    retry_mode = mode;
    rejoin_pending = restart_timer(rejoin_timer, ZIGBEE_RETRY_DELAY_US);
}

static void cancel_rejoin(void)
{
    rejoin_pending = false;
    stop_timer(rejoin_timer);
}

static void start_commissioning(uint8_t mode)
{
    ezb_err_t result = ezb_bdb_start_top_level_commissioning(mode);
    if (result != EZB_ERR_NONE) {
        ESP_LOGW(TAG, "Commissioning request failed: 0x%04x", result);
        schedule_rejoin(mode);
    }
}

static void rejoin_timer_callback(void *arg)
{
    esp_zigbee_lock_acquire(portMAX_DELAY);

    if (rejoin_pending) {
        rejoin_pending = false;

        ESP_LOGI(TAG, "Retry Zigbee commissioning");

        start_commissioning(retry_mode);
    }

    esp_zigbee_lock_release();
}

static void init_rejoin_timer(void)
{
    const esp_timer_create_args_t timer_args = {
        .callback = rejoin_timer_callback,
        .name = "zigbee_rejoin",
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &rejoin_timer));
}

static bool report_attribute(uint16_t cluster_id, uint16_t attr_id)
{
    const ezb_zcl_report_attr_cmd_t report = {
        .cmd_ctrl = {
            .dst_addr = {
                .addr_mode = EZB_APS_ADDR_MODE_DST_ADDR_ENDP_NOT_PRESENT,
            },
            .src_ep = ESP_ZIGBEE_HA_DIMMABLE_LIGHT_EP_ID,
            .cluster_id = cluster_id,
            .manuf_code = EZB_ZCL_STD_MANUF_CODE,
            .fc = {
                .direction = 1,
            },
        },
        .payload = {
            .attr_id = attr_id,
        },
    };
    ezb_err_t result = ezb_zcl_report_attr_cmd_req(&report);
    if (result == EZB_ERR_NONE) {
        ESP_LOGI(TAG, "Report requested: cluster 0x%04x, attr 0x%04x",
                 cluster_id, attr_id);
        return true;
    }
    ESP_LOGW(TAG, "Report failed: cluster 0x%04x, attr 0x%04x, error 0x%04x",
             cluster_id, attr_id, result);
    return false;
}

static void synchronize_led_driver(void)
{
    ezb_zcl_attr_desc_t power_desc = ezb_zcl_get_attr_desc(
        ESP_ZIGBEE_HA_DIMMABLE_LIGHT_EP_ID, EZB_ZCL_CLUSTER_ID_ON_OFF,
        EZB_ZCL_CLUSTER_SERVER, EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID,
        EZB_ZCL_STD_MANUF_CODE
    );
    ezb_zcl_attr_desc_t level_desc = ezb_zcl_get_attr_desc(
        ESP_ZIGBEE_HA_DIMMABLE_LIGHT_EP_ID, EZB_ZCL_CLUSTER_ID_LEVEL,
        EZB_ZCL_CLUSTER_SERVER, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID,
        EZB_ZCL_STD_MANUF_CODE
    );
    uint8_t power = 0;
    uint8_t brightness = 0;
    if (power_desc == EZB_INVALID_ZCL_ATTR_DESC ||
        level_desc == EZB_INVALID_ZCL_ATTR_DESC ||
        ezb_zcl_attr_desc_get_value(power_desc, &power) != EZB_ERR_NONE ||
        ezb_zcl_attr_desc_get_value(level_desc, &brightness) != EZB_ERR_NONE) {
        ESP_LOGW(TAG, "Cannot read light state");
        return;
    }
    esp_err_t result = led_driver_set_state(power != 0, brightness);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "LED synchronization failed: %s", esp_err_to_name(result));
    }
}

static void state_report_timer_callback(void *arg)
{
    ESP_LOGI(TAG, "State report timer fired");

    esp_zigbee_lock_acquire(portMAX_DELAY);

    if (state_report_pending) {
        state_report_pending = false;
        state_report_attempts++;

        ESP_LOGI(TAG, "Synchronize Zigbee light state (attempt %u)",
                 (unsigned)state_report_attempts);

        bool power_ok = report_attribute(
            EZB_ZCL_CLUSTER_ID_ON_OFF,
            EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID
        );

        bool level_ok = report_attribute(
            EZB_ZCL_CLUSTER_ID_LEVEL,
            EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID
        );

        if ((!power_ok || !level_ok) &&
            state_report_attempts < ZIGBEE_STATE_REPORT_MAX_ATTEMPTS) {
            state_report_pending = restart_timer(
                state_report_timer,
                ZIGBEE_STATE_REPORT_RETRY_DELAY_US
            );
        }
    }

    esp_zigbee_lock_release();
}

static void init_state_report_timer(void)
{
    const esp_timer_create_args_t timer_args = {
        .callback = state_report_timer_callback,
        .name = "zigbee_state_report",
    };
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &state_report_timer));
}

static void cancel_state_report(void)
{
    state_report_pending = false;
    stop_timer(state_report_timer);
}

static void schedule_state_report(void)
{
    state_report_attempts = 0;

    state_report_pending = restart_timer(
        state_report_timer,
        ZIGBEE_STATE_REPORT_DELAY_US
    );

    if (state_report_pending) {
        ESP_LOGI(TAG, "State report scheduled");
    }
}

static bool esp_zigbee_app_signal_handler(
    const ezb_app_signal_t *app_signal
)
{
    ezb_app_signal_type_t signal_type =
        ezb_app_signal_get_type(app_signal);

    switch (signal_type) {
    case EZB_ZDO_SIGNAL_SKIP_STARTUP:
        ESP_LOGI(TAG, "Initialize Zigbee stack");

        start_commissioning(
            EZB_BDB_MODE_INITIALIZATION
        );
        break;

    case EZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case EZB_BDB_SIGNAL_DEVICE_REBOOT: {
        ezb_bdb_comm_status_t status =
            *((ezb_bdb_comm_status_t *)
                ezb_app_signal_get_params(app_signal));

        if (status == EZB_BDB_STATUS_SUCCESS) {
            cancel_rejoin();

            bool factory_new = ezb_bdb_is_factory_new();

            ESP_LOGI(TAG, "Device started in %sfactory-reset mode",
                     factory_new ? "" : "non ");

            if (factory_new) {
                start_commissioning(
                    EZB_BDB_MODE_NETWORK_STEERING
                );
            } else {
                ESP_LOGI(TAG, "Device reboot");
                synchronize_led_driver();
                schedule_state_report();
            }
        } else {
            ESP_LOGW(TAG, "Initialization failed: 0x%02x", status);

            schedule_rejoin(EZB_BDB_MODE_INITIALIZATION);
        }

        break;
    }

    case EZB_BDB_SIGNAL_STEERING: {
        ezb_bdb_comm_status_t status =
            *((ezb_bdb_comm_status_t *)
                ezb_app_signal_get_params(app_signal));

        if (status == EZB_BDB_STATUS_SUCCESS) {
            cancel_rejoin();

            ESP_LOGI(TAG, "Successfully joined Zigbee network");
            synchronize_led_driver();
            schedule_state_report();
        } else {
            ESP_LOGW(TAG, "Network steering failed: 0x%02x", status);

            schedule_rejoin(EZB_BDB_MODE_NETWORK_STEERING);
        }

        break;
    }

    case EZB_ZDO_SIGNAL_LEAVE: {
        const ezb_zdo_signal_leave_params_t *params =
            ezb_app_signal_get_params(app_signal);

        cancel_rejoin();
        cancel_state_report();

        ESP_LOGI(TAG, "Left Zigbee network: type 0x%02x",
                 params->leave_type);

        break;
    }

    default:
        break;
    }

    return true;
}

static void zcl_set_attr_value_handler(
    const ezb_zcl_set_attr_value_message_t *message
)
{
    if (message == NULL ||
        message->info.dst_ep != ESP_ZIGBEE_HA_DIMMABLE_LIGHT_EP_ID ||
        message->info.cluster_role != EZB_ZCL_CLUSTER_SERVER ||
        message->info.status != 0 ||
        message->in.attribute.data.value == NULL) {
        return;
    }

    uint16_t cluster_id = message->info.cluster_id;
    uint16_t attr_id = message->in.attribute.id;

    esp_err_t result = ESP_OK;

    switch (cluster_id) {
    case EZB_ZCL_CLUSTER_ID_ON_OFF:
        if (attr_id == EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID) {
            bool power =
                *(uint8_t *)message->in.attribute.data.value != 0;

            result = led_driver_set_power(power);
        }
        break;

    case EZB_ZCL_CLUSTER_ID_LEVEL:
        if (attr_id == EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID) {
            uint8_t brightness =
                *(uint8_t *)message->in.attribute.data.value;

            result = led_driver_set_brightness(brightness);
        }
        break;

    default:
        break;
    }

    if (result != ESP_OK) {
        ESP_LOGE(TAG, "LED driver error: %s", esp_err_to_name(result));
    }
}

static void esp_zigbee_zcl_core_action_handler(
    ezb_zcl_core_action_callback_id_t callback_id,
    void *message
)
{
    switch (callback_id) {
    case EZB_ZCL_CORE_SET_ATTR_VALUE_CB_ID:
        zcl_set_attr_value_handler(message);
        break;

    case EZB_ZCL_CORE_DEFAULT_RSP_CB_ID: {
        if (message == NULL) {
            break;
        }
        ezb_zcl_cmd_default_rsp_message_t *response = message;

        ESP_LOGI(TAG, "Received ZCL Default Response: status(0x%02x)",
                 response->in.status_code);

        break;
    }

    default:
        break;
    }
}

static esp_err_t esp_zigbee_create_zha_dimmable_light_device(void)
{
    ezb_af_device_desc_t dev_desc = ezb_af_create_device_desc();

    ezb_zha_dimmable_light_config_t light_cfg =
        EZB_ZHA_DIMMABLE_LIGHT_CONFIG();

    light_cfg.basic_cfg.power_source = 0x01;
    light_cfg.on_off_cfg.on_off = false;
    light_cfg.level_cfg.current_level = LED_MAX_BRIGHTNESS;

    ezb_af_ep_desc_t ep_desc = ezb_zha_create_dimmable_light(
        ESP_ZIGBEE_HA_DIMMABLE_LIGHT_EP_ID,
        &light_cfg
    );

    ezb_zcl_cluster_desc_t basic_desc =
        ezb_af_endpoint_get_cluster_desc(
            ep_desc,
            EZB_ZCL_CLUSTER_ID_BASIC,
            EZB_ZCL_CLUSTER_SERVER
        );

    ESP_ERROR_CHECK(
        ezb_zcl_basic_cluster_desc_add_attr(
            basic_desc,
            EZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID,
            (void *)ESP_MANUFACTURER_NAME
        )
    );

    ESP_ERROR_CHECK(
        ezb_zcl_basic_cluster_desc_add_attr(
            basic_desc,
            EZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID,
            (void *)ESP_MODEL_IDENTIFIER
        )
    );

    ezb_zcl_cluster_desc_t level_desc =
        ezb_af_endpoint_get_cluster_desc(
            ep_desc,
            EZB_ZCL_CLUSTER_ID_LEVEL,
            EZB_ZCL_CLUSTER_SERVER
        );

    static const uint8_t startup_current_level = 0xFF;
    static const uint8_t on_level = EZB_ZCL_LEVEL_ON_LEVEL_DEFAULT_VALUE;

    ESP_ERROR_CHECK(
        ezb_zcl_level_cluster_desc_add_attr(
            level_desc,
            EZB_ZCL_ATTR_LEVEL_START_UP_CURRENT_LEVEL_ID,
            &startup_current_level
        )
    );

    ESP_ERROR_CHECK(
        ezb_zcl_level_cluster_desc_add_attr(
            level_desc,
            EZB_ZCL_ATTR_LEVEL_ON_LEVEL_ID,
            &on_level
        )
    );

    ezb_zcl_attr_desc_t current_level_desc =
        ezb_zcl_cluster_get_attr_desc(
            level_desc,
            EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID,
            EZB_ZCL_STD_MANUF_CODE
        );

    ESP_ERROR_CHECK(
        current_level_desc != EZB_INVALID_ZCL_ATTR_DESC
            ? ESP_OK
            : ESP_ERR_NOT_FOUND
    );

    ezb_zcl_attr_access_t current_level_access =
        ezb_zcl_attr_desc_get_access(current_level_desc);

    ESP_ERROR_CHECK(
        ezb_zcl_attr_desc_set_access(
            current_level_desc,
            current_level_access | EZB_ZCL_ATTR_ACCESS_PERSISTENT
        )
    );

    ESP_LOGI(TAG, "CurrentLevel access: 0x%02x -> 0x%02x",
             (unsigned)current_level_access,
             (unsigned)ezb_zcl_attr_desc_get_access(current_level_desc));

    ezb_zcl_cluster_desc_t on_off_desc =
        ezb_af_endpoint_get_cluster_desc(
            ep_desc,
            EZB_ZCL_CLUSTER_ID_ON_OFF,
            EZB_ZCL_CLUSTER_SERVER
        );

    static const uint8_t startup_on_off =
        EZB_ZCL_ON_OFF_START_UP_ON_OFF_SET_ON_OFF_TO_OFF;

    ESP_ERROR_CHECK(
        ezb_zcl_on_off_cluster_desc_add_attr(
            on_off_desc,
            EZB_ZCL_ATTR_ON_OFF_START_UP_ON_OFF_ID,
            &startup_on_off
        )
    );

    ESP_ERROR_CHECK(ezb_af_device_add_endpoint_desc(dev_desc, ep_desc));
    ESP_ERROR_CHECK(ezb_af_device_desc_register(dev_desc));

    ezb_zcl_core_action_handler_register(
        esp_zigbee_zcl_core_action_handler
    );

    return ESP_OK;
}

static esp_err_t esp_zigbee_setup_commissioning(void)
{
    ezb_nwk_set_min_join_lqi(20);
    ezb_aps_secur_enable_distributed_security(false);

    ESP_ERROR_CHECK(
        ezb_bdb_set_primary_channel_set(
            ESP_ZIGBEE_PRIMARY_CHANNEL_MASK
        )
    );

    ESP_ERROR_CHECK(
        ezb_bdb_set_secondary_channel_set(
            ESP_ZIGBEE_SECONDARY_CHANNEL_MASK
        )
    );

    ESP_ERROR_CHECK(
        ezb_app_signal_add_handler(esp_zigbee_app_signal_handler)
    );

    return ESP_OK;
}

static void esp_zigbee_stack_main_task(void *pvParameters)
{
    esp_zigbee_config_t config = {
        .device_config = {
            .device_type = EZB_NWK_DEVICE_TYPE_ROUTER,
            .install_code_policy = false,
            .zczr_config = {
                .max_children = ZIGBEE_MAX_CHILDREN,
            },
        },
        .platform_config = {
            .storage_partition_name = "nvs",
            .radio_config = {
                .radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE,
            },
        },
    };

    ESP_ERROR_CHECK(esp_zigbee_init(&config));
    ESP_ERROR_CHECK(esp_zigbee_setup_commissioning());
    ESP_ERROR_CHECK(esp_zigbee_create_zha_dimmable_light_device());
    ESP_ERROR_CHECK(esp_zigbee_start(false));

    esp_zigbee_launch_mainloop();
    esp_zigbee_deinit();

    vTaskDelete(NULL);
}

void app_main(void)
{
    ESP_ERROR_CHECK(led_driver_init());
    ESP_ERROR_CHECK(nvs_flash_init());

    init_rejoin_timer();
    init_state_report_timer();

    ESP_LOGI(TAG, "Start ESP Zigbee Stack");

    BaseType_t result = xTaskCreate(
        esp_zigbee_stack_main_task,
        "Zigbee_main",
        4096,
        NULL,
        5,
        NULL
    );

    ESP_ERROR_CHECK(result == pdPASS ? ESP_OK : ESP_FAIL);
}
