extern "C" {
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_sleep.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_hs_adv.h"

#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include <string.h>
}

static const char *TAG = "NIMBLE_ADV";

// 제조사 데이터
static uint8_t mfg_data[] = {
    0x34, 0x12,   // company ID (LE)
    0x10, 0x27,   // temp * 100 (예시)
    0x00          // reason
};

static uint8_t g_own_addr_type = BLE_OWN_ADDR_PUBLIC; // infer 결과로 갱신됨

static int gap_event_cb(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_ADV_COMPLETE:
        ESP_LOGI(TAG, "Advertising complete, reason=%d", event->adv_complete.reason);
        break;
    default:
        break;
    }
    return 0;
}

// 광고를 “1회 송신 느낌”으로 짧게만 하고 끄기 위한 task
// static void adv_stop_task(void *arg)
// {
//     uint32_t ms = (uint32_t)(uintptr_t)arg;
//     vTaskDelay(pdMS_TO_TICKS(ms));

//     int rc = ble_gap_adv_stop();
//     ESP_LOGI(TAG, "Advertising stopped (rc=%d)", rc);

//     vTaskDelete(NULL);
// }

static void start_advertising(void)
{
    struct ble_gap_adv_params adv_params{};
    adv_params.conn_mode = BLE_GAP_CONN_MODE_NON;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

    struct ble_hs_adv_fields fields{};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;

    // ✅ 광고에 이름 포함 (찾기 쉽게)
    const char *name = ble_svc_gap_device_name();   // "ESP32_ADV"
    fields.name = (uint8_t *)name;
    fields.name_len = (uint8_t)strlen(name);
    fields.name_is_complete = 1;

    // 제조사 데이터
    fields.mfg_data = mfg_data;
    fields.mfg_data_len = sizeof(mfg_data);

    // IDF v5.5.2 방식: adv payload 버퍼 + 길이 포인터
    uint8_t adv_data[BLE_HS_ADV_MAX_SZ];
    uint8_t adv_len = 0;

    int rc = ble_hs_adv_set_fields(
        &fields,
        adv_data,
        &adv_len,
        BLE_HS_ADV_MAX_SZ
    );

    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_adv_set_fields failed: %d", rc);
        return;
    }

    rc = ble_gap_adv_set_data(adv_data, adv_len);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_set_data failed: %d", rc);
        return;
    }

    rc = ble_gap_adv_start(
        g_own_addr_type,   // ✅ infer 결과 사용
        NULL,              // any peer
        BLE_HS_FOREVER,
        &adv_params,
        gap_event_cb,
        NULL
    );

    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_start failed: %d", rc);
        return;
    }

    ESP_LOGI(TAG, "Advertising started (NimBLE), len=%u", adv_len);

    // ✅ “1회 송신” 느낌: 500ms 정도 광고 후 stop (task로 예약)
   // xTaskCreate(adv_stop_task, "adv_stop", 6144, (void*)500, 5, nullptr);
}

// 🔥 5초마다 1회 송신 반복 태스크
static void adv_cycle_task(void *arg)
{
    const uint32_t adv_on_ms  = 500;   // 광고 켜두는 시간 (0.5초)
    const uint32_t adv_off_ms = 5000;  // 다음 송신까지 5초 대기

    while (1) {

        // 광고 시작
        start_advertising();

        // 0.5초 동안 송신
        vTaskDelay(pdMS_TO_TICKS(adv_on_ms));

        // 광고 중지
        int rc = ble_gap_adv_stop();
        ESP_LOGI(TAG, "Advertising stopped (rc=%d)", rc);

        // 5초 대기
        vTaskDelay(pdMS_TO_TICKS(adv_off_ms));
    }
}

static void on_sync(void)
{
    // 주소 타입 자동 추론
    int rc = ble_hs_id_infer_auto(0, &g_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_id_infer_auto failed: %d", rc);
        return;
    }
    // 🔥 반복 태스크 시작
    xTaskCreate(adv_cycle_task, "adv_cycle", 4096, NULL, 5, NULL);

}

extern "C" void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init failed: %d", (int)err);
        return;
    }

    nimble_port_init();

    // GAP/GATT 기본 서비스 init (안전)
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set("ESP32_ADV");

    ble_hs_cfg.sync_cb = on_sync;

    // NimBLE host task 시작
    nimble_port_freertos_init([](void *) {
        nimble_port_run();
    });
}