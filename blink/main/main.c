#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "freertos/event_groups.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "nvs_flash.h"
#include "wifi.h"

#define TRAFFIC_LIGHT_COUNT 2
#define RED_SECONDS 3
#define GREEN_SECONDS 3
#define YELLOW_SECONDS 1
#define MQTT_CONNECTED_BIT BIT0
#define TRAFFIC_MQTT_BROKER_URI "mqtt://192.168.137.1:1883"
#define TRAFFIC_MQTT_BROKER_USERNAME ""
#define TRAFFIC_MQTT_BROKER_PASSWORD ""

static const char *TAG = "trafficlight";
static EventGroupHandle_t mqtt_event_group;
static esp_mqtt_client_handle_t mqtt_client;

typedef enum {
    RED,
    GREEN,
    YELLOW
} traffic_light_state_t;

typedef struct {
    gpio_num_t red;
    gpio_num_t yellow;
    gpio_num_t green;
    const char *mqtt_topic;
} traffic_light_t;

static traffic_light_t lights[TRAFFIC_LIGHT_COUNT] = {
    {
        .red = GPIO_NUM_26,
        .yellow = GPIO_NUM_27,
        .green = GPIO_NUM_14,
        .mqtt_topic = "trafficlights/light1/state",
    },
    {
        .red = GPIO_NUM_32,
        .yellow = GPIO_NUM_33,
        .green = GPIO_NUM_25,
        .mqtt_topic = "trafficlights/light2/state",
    },
};

static const char *state_name(traffic_light_state_t state)
{
    switch (state) {
    case RED:
        return "RED";
    case GREEN:
        return "GREEN";
    case YELLOW:
        return "YELLOW";
    }

    return "UNKNOWN";
}

static void set_all_lights(traffic_light_state_t state)
{
    for (size_t i = 0; i < TRAFFIC_LIGHT_COUNT; i++) {
        gpio_set_level(lights[i].red, state == RED);
        gpio_set_level(lights[i].yellow, state == YELLOW);
        gpio_set_level(lights[i].green, state == GREEN);

        if (xEventGroupGetBits(mqtt_event_group) & MQTT_CONNECTED_BIT) {
            int message_id = esp_mqtt_client_publish(
                mqtt_client, lights[i].mqtt_topic, state_name(state), 0, 1, 1);
            if (message_id < 0) {
                ESP_LOGW(TAG, "Failed to publish state for %s",
                         lights[i].mqtt_topic);
            }
        }
    }
}

static void mqtt_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    (void)arg;
    (void)event_base;

    if (event_id == MQTT_EVENT_CONNECTED) {
        ESP_LOGI(TAG, "Connected to MQTT broker");
        xEventGroupSetBits(mqtt_event_group, MQTT_CONNECTED_BIT);
    } else if (event_id == MQTT_EVENT_DISCONNECTED) {
        ESP_LOGW(TAG, "Disconnected from MQTT broker");
        xEventGroupClearBits(mqtt_event_group, MQTT_CONNECTED_BIT);
    } else if (event_id == MQTT_EVENT_ERROR) {
        esp_mqtt_event_handle_t event = event_data;
        if (event->error_handle != NULL) {
            ESP_LOGE(TAG,
                     "MQTT connection error (type=%d, broker_return=%d, "
                     "tls_error=%s, socket_errno=%d)",
                     event->error_handle->error_type,
                     event->error_handle->connect_return_code,
                     esp_err_to_name(event->error_handle->esp_tls_last_esp_err),
                     event->error_handle->esp_transport_sock_errno);
        } else {
            ESP_LOGE(TAG, "MQTT connection error without error details");
        }
    }
}

static void traffic_light_task(void *arg)
{
    (void)arg;

    for (;;) {
        set_all_lights(RED);
        vTaskDelay(pdMS_TO_TICKS(RED_SECONDS * 1000));

        set_all_lights(GREEN);
        vTaskDelay(pdMS_TO_TICKS(GREEN_SECONDS * 1000));

        set_all_lights(YELLOW);
        vTaskDelay(pdMS_TO_TICKS(YELLOW_SECONDS * 1000));
    }
}

static void mqtt_app_start(void)
{
    esp_mqtt_client_config_t mqtt_config = {
        .broker.address.uri = TRAFFIC_MQTT_BROKER_URI,
        .credentials.username =
            TRAFFIC_MQTT_BROKER_USERNAME[0] == '\0'
                ? NULL
                : TRAFFIC_MQTT_BROKER_USERNAME,
        .credentials.authentication.password =
            TRAFFIC_MQTT_BROKER_PASSWORD[0] == '\0'
                ? NULL
                : TRAFFIC_MQTT_BROKER_PASSWORD,
    };

    ESP_LOGI(TAG, "Starting MQTT client for %s",
             TRAFFIC_MQTT_BROKER_URI);
    mqtt_client = esp_mqtt_client_init(&mqtt_config);
    ESP_ERROR_CHECK(mqtt_client == NULL ? ESP_ERR_NO_MEM : ESP_OK);
    ESP_ERROR_CHECK(esp_mqtt_client_register_event(
        mqtt_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL));
    ESP_ERROR_CHECK(esp_mqtt_client_start(mqtt_client));
}

void app_main(void)
{
    mqtt_event_group = xEventGroupCreate();
    ESP_ERROR_CHECK(mqtt_event_group == NULL ? ESP_ERR_NO_MEM : ESP_OK);

    for (size_t i = 0; i < TRAFFIC_LIGHT_COUNT; i++) {
        const traffic_light_t *light = &lights[i];
        gpio_reset_pin(light->red);
        gpio_reset_pin(light->yellow);
        gpio_reset_pin(light->green);
        gpio_set_direction(light->red, GPIO_MODE_OUTPUT);
        gpio_set_direction(light->yellow, GPIO_MODE_OUTPUT);
        gpio_set_direction(light->green, GPIO_MODE_OUTPUT);
        gpio_set_level(light->red, 1);
        gpio_set_level(light->yellow, 0);
        gpio_set_level(light->green, 0);
    }

    ESP_LOGI(TAG, "Traffic light controller started");

    BaseType_t task_created = xTaskCreate(
        traffic_light_task, "traffic_lights", 3072, NULL, 5, NULL);
    ESP_ERROR_CHECK(task_created == pdPASS ? ESP_OK : ESP_FAIL);

    ESP_ERROR_CHECK(nvs_flash_init());
    if (!wifi_init_sta()) {
    ESP_LOGE(TAG, "Wi-Fi connection failed. MQTT will not start.");
    return;
}

    ESP_LOGI(TAG, "Wi-Fi connected. Starting MQTT...");

    mqtt_app_start();
}