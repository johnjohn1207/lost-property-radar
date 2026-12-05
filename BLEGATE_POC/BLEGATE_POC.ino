// =========================================================================
// 失物雷達（Lost Property Radar）- 主控總指揮入口
// =========================================================================
// 所有底層驅動與服務皆封裝於 src/ 目錄：
//   - src/drv_ble.*         : Core 0 NimBLE 2.6 + 1D 卡爾曼濾波
//   - src/drv_nfc.*         : PN512 (I2C 0x28) 管理員白卡消音 + 標籤讀卡
//   - src/drv_buzzer.*      : Core 1 非阻塞蜂鳴器狀態機（4 種反應）
//   - src/net_service.*     : Wi-Fi 守護 + NTP 校時 + HTTP/HTTPS 上報補傳
//   - src/storage_manager.* : NVS 動態參數 + LittleFS 斷網環形緩衝
//   - src/web_portal.*      : 本機 Port 80 維護網頁
// =========================================================================

#include <esp_task_wdt.h>
#include <esp_idf_version.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "config.h"
#include "src/app_types.h"
#include "src/drv_buzzer.h"
#include "src/drv_ble.h"
#include "src/drv_nfc.h"
#include "src/storage_manager.h"
#include "src/web_portal.h"
#include "src/net_service.h"

SystemConfig sysConfig;
QueueHandle_t eventQueue = nullptr;
unsigned long lastNfcPoll = 0;

// 啟用 30 秒硬體看門狗（自動相容 Arduino ESP32 Core 2.x 與 3.x）
void initWatchdog(uint32_t timeoutSec) {
#if ESP_IDF_VERSION_MAJOR >= 5
  esp_task_wdt_config_t wdtConfig = {
    .timeout_ms = timeoutSec * 1000,
    .idle_core_mask = 0,
    .trigger_panic = true
  };
  esp_task_wdt_reconfigure(&wdtConfig);
#else
  esp_task_wdt_init(timeoutSec, true);
#endif
  esp_task_wdt_add(NULL);
}

// 將 config.h 的出廠掛失陣列轉為預設 CSV 字串
String buildDefaultLostCsv() {
  String csv = "";
  for (size_t i = 0; i < LOST_ITEMS_COUNT; i++) {
    if (i > 0) csv += ",";
    csv += LOST_ITEMS[i];
  }
  return csv;
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  // 1. 啟動蜂鳴器背景任務並載入 NVS / LittleFS 儲存
  buzzerInit(BUZZER_PIN);
  sysConfig = { GATE_ID, LOCATION_DESC, RSSI_THRESHOLD, buildDefaultLostCsv() };
  storageInit(sysConfig);

  // 2. 連線 Wi-Fi、啟動 NTP 校時與本機維護網頁
  netInit(&sysConfig, SERVER_URL, API_KEY, LED_PIN, HTTP_MAX_RETRIES, WIFI_MAX_DISCONNECT_TICKS);
  webPortalInit(&sysConfig, bleSetRssiThreshold);

  // 3. 啟用看門狗、建立跨核佇列並啟動 BLE + PN512 雙模感測
  initWatchdog(30);
  eventQueue = xQueueCreate(MAX_PENDING_EVENTS, sizeof(GateEvent));
  bleInit(eventQueue, TARGET_PREFIX, sysConfig.rssiThreshold, CONFIRM_HITS, CONFIRM_WINDOW_MS, COOLDOWN_MS);
  nfcInit(eventQueue, NFC_I2C_ADDR, NFC_RST_PIN, ADMIN_CARD_UID);

  Serial.printf("ESP32 閘門 [%s - %s] 已就緒！（剩餘記憶體: %d KB）\n",
                sysConfig.gateId.c_str(), sysConfig.locationDesc.c_str(), ESP.getFreeHeap() / 1024);
  playBuzzer(SOUND_SHORT_2);
}

void loop() {
  esp_task_wdt_reset();          // 1. 定期餵狗防卡死
  webPortalHandleClient();       // 2. 處理手機維護頁連線
  netHeartbeatTick();            // 3. 每 5 秒心跳與斷線重連守護

  // 4. 每 100 ms 非阻塞輪詢 PN512（管理員白卡消音 / 物品標籤刷卡）
  if (millis() - lastNfcPoll >= 100) {
    lastNfcPoll = millis();
    nfcPollOnce();
  }

  // 5. 優先處理來自 Core 0 (BLE) 或 NFC 的即時事件
  GateEvent ev;
  if (xQueueReceive(eventQueue, &ev, pdMS_TO_TICKS(50)) == pdTRUE) {
    blePauseForWifi();
    delay(80);
    do {
      netSendEvent(ev, false);
    } while (xQueueReceive(eventQueue, &ev, 0) == pdTRUE);
    bleResumeAfterWifi();
  }

  // 6. 復網後背景補傳 LittleFS 離線快取
  netReplayOfflineTick(blePauseForWifi, bleResumeAfterWifi);
}
