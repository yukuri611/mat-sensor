#include <stdio.h>
#include <string.h>

#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// しきい値（この値を超えたら「踏まれた」と判断）
#define THRESHOLD 2400

// タイムアウト時間（ミリ秒）
// 片方を踏んでから、もう片方を踏むまでの制限時間
#define SEQUENCE_TIMEOUT_MS 5000

// ピン設定
// GPIO 34 = ADC1_CHANNEL_6
// GPIO 35 = ADC1_CHANNEL_7
#define ADC_CHAN_MAT1 ADC_CHANNEL_6  // 玄関側（親機, mat1）
#define ADC_CHAN_MAT2 ADC_CHANNEL_7  // 室内側（子機, mat2）

static const char* TAG = "MAT_SYSTEM";

typedef enum {
    STATE_IDLE,       // 待機中
    STATE_WAIT_MAT2,  // マット1が踏まれた -> マット2待ち（帰宅モード）
    STATE_WAIT_MAT1   // マット2が踏まれた -> マット1待ち（外出モード）
} app_state_t;

void app_main(void) {
    // --- 1. ADC（アナログ入力）の初期化 ---
    adc_oneshot_unit_handle_t adc1_handle;
    adc_oneshot_unit_init_cfg_t init_config1 = {
        .unit_id = ADC_UNIT_1,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_config1, &adc1_handle));

    // チャンネル設定（感度などを設定）
    adc_oneshot_chan_cfg_t config = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_DB_11,  // 3.3Vレンジまで測定可能
    };
    ESP_ERROR_CHECK(
        adc_oneshot_config_channel(adc1_handle, ADC_CHAN_MAT1, &config));
    ESP_ERROR_CHECK(
        adc_oneshot_config_channel(adc1_handle, ADC_CHAN_MAT2, &config));

    ESP_LOGI(TAG, "System Initialized. Start sensing...");

    // --- 2. 変数準備 ---
    app_state_t current_state = STATE_IDLE;
    int64_t start_time = 0;       // 時間計測用
    int64_t last_print_time = 0;  // 前回のprint時刻
    int mat1_val = 0;
    int mat2_val = 0;

    // --- 3. メインループ ---
    while (1) {
        // センサー値を読み取る
        ESP_ERROR_CHECK(
            adc_oneshot_read(adc1_handle, ADC_CHAN_MAT1, &mat1_val));
        ESP_ERROR_CHECK(
            adc_oneshot_read(adc1_handle, ADC_CHAN_MAT2, &mat2_val));

        // 現在時刻を取得（ミリ秒）
        int64_t now = esp_timer_get_time() / 1000;
        // デバッグ用: 2秒ごとに値を表示
        if (now - last_print_time >= 2000) {
            printf("Mat1: %d, Mat2: %d\n", mat1_val, mat2_val);
            last_print_time = now;
        }

        switch (current_state) {
            // --------------------------------------------------
            // 状態: 待機中
            // --------------------------------------------------
            case STATE_IDLE:
                if (mat1_val > THRESHOLD) {
                    ESP_LOGI(
                        TAG,
                        ">>> Mat 1 (Entrance) Triggered! Waiting for Mat 2...");
                    current_state = STATE_WAIT_MAT2;
                    start_time = now;
                    vTaskDelay(pdMS_TO_TICKS(500));
                } else if (mat2_val > THRESHOLD) {
                    ESP_LOGI(
                        TAG,
                        ">>> Mat 2 (Room) Triggered! Waiting for Mat 1...");
                    current_state = STATE_WAIT_MAT1;
                    start_time = now;
                    vTaskDelay(pdMS_TO_TICKS(500));
                }
                break;

            // --------------------------------------------------
            // 状態: 帰宅判定中（1を踏んで、2を待っている）
            // --------------------------------------------------
            case STATE_WAIT_MAT2:
                if (mat2_val > THRESHOLD) {
                    // 1 -> 2 の順で踏まれた
                    printf(
                        "DETECT:RETURN\n");  // Raspberry Piが読み取るキーワード
                    ESP_LOGI(TAG, "Event Confirmed: RETURN HOME (1->2)");

                    // 次の反応まで少し休む（連続検知防止）
                    vTaskDelay(pdMS_TO_TICKS(2000));
                    current_state = STATE_IDLE;
                } else if (now - start_time > SEQUENCE_TIMEOUT_MS) {
                    // 時間切れ（マット1だけ踏んで戻った場合など）
                    ESP_LOGW(TAG, "Timeout: Resetting to IDLE");
                    current_state = STATE_IDLE;
                }
                break;

            // --------------------------------------------------
            // 状態: 外出判定中（2を踏んで、1を待っている）
            // --------------------------------------------------
            case STATE_WAIT_MAT1:
                if (mat1_val > THRESHOLD) {
                    // 2 -> 1 の順で踏まれた
                    printf(
                        "DETECT:GO_OUT\n");  // Raspberry Piが読み取るキーワード
                    ESP_LOGI(TAG, "Event Confirmed: GO OUT (2->1)");

                    vTaskDelay(pdMS_TO_TICKS(2000));
                    current_state = STATE_IDLE;
                } else if (now - start_time > SEQUENCE_TIMEOUT_MS) {
                    // 時間切れ
                    ESP_LOGW(TAG, "Timeout: Resetting to IDLE");
                    current_state = STATE_IDLE;
                }
                break;
        }

        // ループ頻度の調整（10msごとにチェック）
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
