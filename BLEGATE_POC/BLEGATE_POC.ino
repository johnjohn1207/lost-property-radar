// =========================================================================
// 失物雷達（Lost Property Radar）- 主控入口（階段 3：工業級韌性完整版）
// =========================================================================
// 架構分工：
//   - Core 0 (drv_ble.cpp)       : NimBLE 2.x + 1D 卡爾曼濾波 + NTP 時間戳 -> Queue
//   - Core 1 (本檔案 loop)       : Wi-Fi 守護 + HTTPS 上報 + LittleFS 斷網補傳
//   - Core 1 (drv_buzzer.cpp)    : 有源蜂鳴器非阻塞狀態機（優先權搶佔）
//   - storage_manager.*          : NVS 設定持久化 + LittleFS 離線環形緩衝
//   - web_portal.*               : 本機 Port 80 維護頁（免重燒動態調參）
//   - filter_rssi.*              : 純數學 1D 卡爾曼濾波器
// =========================================================================

#include <WiFi.h>
#include <WiFiManager.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <esp_task_wdt.h>
#include <esp_idf_version.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <time.h>

#include "config.h"
#include "src/app_types.h"
#include "src/drv_buzzer.h"
#include "src/drv_ble.h"
#include "src/storage_manager.h"
#include "src/web_portal.h"

SystemConfig sysConfig;             // 執行期系統設定（由 NVS 載入並可於 Web 即時修改）
QueueHandle_t eventQueue = nullptr; // Core 0 -> Core 1 跨核事件佇列
unsigned long lastHeartbeat = 0;
unsigned long lastReplayAttempt = 0;
int wifiDisconnectTicks = 0;

// =========================================================================
// 1. 輔助函式：看門狗、指示燈、掛失清單 CSV 比對
// =========================================================================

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

void blinkLed() {
  digitalWrite(LED_PIN, HIGH);
  delay(80);
  digitalWrite(LED_PIN, LOW);
  delay(80);
  digitalWrite(LED_PIN, HIGH);
  delay(80);
  digitalWrite(LED_PIN, LOW);
}

// 依據 sysConfig.lostItemsCsv（逗號分隔）即時比對是否為掛失物品
bool isLostItem(const char* itemName) {
  String target = String(itemName);
  target.trim();
  String csv = sysConfig.lostItemsCsv;
  int start = 0;
  while (start <= csv.length()) {
    int comma = csv.indexOf(',', start);
    String token = (comma == -1) ? csv.substring(start) : csv.substring(start, comma);
    token.trim();
    if (token.length() > 0 && token.equals(target)) {
      return true;
    }
    if (comma == -1) break;
    start = comma + 1;
  }
  return false;
}

// 將 config.h 的出廠預設陣列組合成預設 CSV 字串
String buildDefaultLostCsv() {
  String csv = "";
  for (size_t i = 0; i < LOST_ITEMS_COUNT; i++) {
    if (i > 0) csv += ",";
    csv += LOST_ITEMS[i];
  }
  return csv;
}

// =========================================================================
// 2. 網路上報與離線容錯（運行於 Core 1）
// =========================================================================

bool postEventOnce(const String& jsonString) {
  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.setTimeout(10000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);

  http.begin(client, SERVER_URL);
  http.addHeader("Content-Type", "application/json");
  if (strlen(API_KEY) > 0) {
    http.addHeader("Authorization", String("Bearer ") + API_KEY);
  }

  int httpResponseCode = http.POST(jsonString);
  Serial.printf("伺服器回應碼: %d\n", httpResponseCode);
  http.end();

  if (httpResponseCode == 200 || httpResponseCode == 201 || httpResponseCode == 302) {
    return true;
  }
  Serial.printf("上傳失敗，錯誤原因: %s\n", http.errorToString(httpResponseCode).c_str());
  return false;
}

// isReplay = true 代表為斷網補傳（補傳失敗時維持留在 Flash，不重複寫入）
bool sendGateEvent(const GateEvent& ev, bool isReplay) {
  bool lost = isLostItem(ev.itemName);

  // 【即時邊緣回饋】一偵測到過閘立刻響鈴（不等網路來回），上傳於背景接續執行
  if (!isReplay) {
    if (lost) {
      Serial.println(">>> [警報] 偵測到已掛失物品！立即現場攔截 <<<");
      playBuzzer(SOUND_ALERT);
    } else {
      playBuzzer(SOUND_SHORT_1); // 一般過閘立刻短鳴 1 聲
    }
  }

  // 若目前斷網，即時事件直接寫入 LittleFS 離線快取，避免遺失
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[離線保護] Wi-Fi 未連線，改存 LittleFS 等待復網補傳");
    if (!isReplay) {
      storagePushOfflineEvent(ev);
      if (!lost) playBuzzer(SOUND_LONG_ERROR);
    }
    return false;
  }

  // 優先使用 NTP 真實 Unix Timestamp；若尚未校時則回退使用開機毫秒數
  unsigned long ts = (ev.epochTime > 0) ? ev.epochTime : millis();

  String jsonString = "{\"gate_id\":\"" + sysConfig.gateId + "\"," +
                      "\"location\":\"" + sysConfig.locationDesc + "\"," +
                      "\"item_name\":\"" + String(ev.itemName) + "\"," +
                      "\"ble_id\":\"" + String(ev.mac) + "\"," +
                      "\"rssi\":" + String(ev.rssi) + "," +
                      "\"timestamp\":" + String(ts) + "}";

  Serial.printf("\n--- [%s] ---\n", isReplay ? "離線補傳事件" : "即時過閘事件");
  Serial.printf("閘門: %s | 濾波 RSSI: %d dBm (原始: %d dBm) | 時間戳: %lu\n",
                sysConfig.gateId.c_str(), ev.rssi, ev.rawRssi, ts);
  Serial.printf("JSON 內容: %s\n", jsonString.c_str());

  bool success = false;
  for (int attempt = 1; attempt <= HTTP_MAX_RETRIES; attempt++) {
    esp_task_wdt_reset();
    if (attempt > 1) {
      Serial.printf("第 %d 次重試上傳...\n", attempt);
      delay(500);
    }
    if (postEventOnce(jsonString)) {
      success = true;
      break;
    }
  }

  if (success) {
    Serial.println(">>> 上傳成功！ <<<");
    blinkLed(); // 板載藍燈閃爍代表雲端正式寫入完成
  } else {
    Serial.println(">>> 上傳失敗，已轉入 LittleFS 離線快取 <<<");
    if (!isReplay) {
      storagePushOfflineEvent(ev);
      if (!lost) playBuzzer(SOUND_LONG_ERROR);
    }
  }
  Serial.println("--------------------------\n");
  return success;
}

// =========================================================================
// 3. 開機初始化
// =========================================================================

void setup() {
  Serial.begin(115200);
  WiFi.setSleep(false);

  // 1. 初始化 LED 與蜂鳴器背景任務
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);
  buzzerInit(BUZZER_PIN);

  // 2. 先填入 config.h 出廠預設值，再由 NVS 覆蓋為現場保存設定並掛載 LittleFS
  sysConfig.gateId        = GATE_ID;
  sysConfig.locationDesc  = LOCATION_DESC;
  sysConfig.rssiThreshold = RSSI_THRESHOLD;
  sysConfig.lostItemsCsv  = buildDefaultLostCsv();
  storageInit(sysConfig);

  // 3. WiFiManager 自動配網（使用 NVS 中的 gateId 命名熱點）
  WiFiManager wm;
  wm.setConfigPortalTimeout(180);
  wm.setAPCallback([](WiFiManager* myWiFiManager) {
    playBuzzer(SOUND_LONG_ERROR);
  });

  String apName = "Radar-Setup-" + sysConfig.gateId;
  Serial.printf("啟動配網熱點: %s\n", apName.c_str());
  if (!wm.autoConnect(apName.c_str())) {
    Serial.println("配網逾時，重新啟動晶片...");
    ESP.restart();
  }
  Serial.printf("\n[%s] Wi-Fi 連線成功！IP: %s\n",
                sysConfig.gateId.c_str(), WiFi.localIP().toString().c_str());

  // 4. 啟動背景 NTP 網路校時（台灣 UTC+8 = 28800 秒）
  configTime(8 * 3600, 0, "pool.ntp.org", "time.google.com");

  // 5. 啟動本機 Web 維護介面（手機輸入上方 IP 即可免重燒調參）
  webPortalInit(&sysConfig, bleSetRssiThreshold);

  // 6. 啟用 30 秒硬體看門狗與跨核 Queue
  initWatchdog(30);
  eventQueue = xQueueCreate(MAX_PENDING_EVENTS, sizeof(GateEvent));

  // 7. 啟動 Core 0 獨立 NimBLE + 卡爾曼濾波感測任務
  bleInit(eventQueue,
          TARGET_PREFIX,
          sysConfig.rssiThreshold,
          CONFIRM_HITS,
          CONFIRM_WINDOW_MS,
          COOLDOWN_MS);

  Serial.printf("ESP32 閘門 [%s - %s] 已就緒！（剩餘記憶體: %d KB | 離線待補傳: %u 筆）\n",
                sysConfig.gateId.c_str(),
                sysConfig.locationDesc.c_str(),
                ESP.getFreeHeap() / 1024,
                (unsigned int)storageGetOfflineCount());
  playBuzzer(SOUND_SHORT_2);
}

// =========================================================================
// 4. 主迴圈（Core 1：Web 維護頁 + Wi-Fi 守護 + 即時上傳 + 離線補傳）
// =========================================================================

void loop() {
  esp_task_wdt_reset();

  // 處理手機瀏覽器對本機維護頁的請求
  webPortalHandleClient();

  // 【區塊 A：每 5 秒心跳監控 + Wi-Fi 斷線守護】
  if (millis() - lastHeartbeat > 5000) {
    bool isConnected = (WiFi.status() == WL_CONNECTED);
    Serial.printf("[%s 健康運作中] IP: %s | 剩餘記憶體: %d KB | 離線快取: %u | Wi-Fi: %s\n",
                  sysConfig.gateId.c_str(),
                  WiFi.localIP().toString().c_str(),
                  ESP.getFreeHeap() / 1024,
                  (unsigned int)storageGetOfflineCount(),
                  isConnected ? "正常" : "中斷");

    if (!isConnected) {
      wifiDisconnectTicks++;
      if (wifiDisconnectTicks == 1) {
        playBuzzer(SOUND_LONG_ERROR);
      }
      Serial.printf("[Wi-Fi 守護] 偵測到斷線（第 %d/%d 次），嘗試自動重連...\n",
                    wifiDisconnectTicks, WIFI_MAX_DISCONNECT_TICKS);
      WiFi.reconnect();

      if (wifiDisconnectTicks >= WIFI_MAX_DISCONNECT_TICKS) {
        Serial.println("[Wi-Fi 守護] 斷線超過 60 秒無法恢復，重新啟動晶片...");
        ESP.restart();
      }
    } else {
      wifiDisconnectTicks = 0;
    }
    lastHeartbeat = millis();
  }

  // 【區塊 B：優先處理 Core 0 即時送來的過閘事件】
  GateEvent ev;
  if (xQueueReceive(eventQueue, &ev, pdMS_TO_TICKS(50)) == pdTRUE) {
    blePauseForWifi();
    delay(80);
    do {
      sendGateEvent(ev, false);
    } while (xQueueReceive(eventQueue, &ev, 0) == pdTRUE);
    bleResumeAfterWifi();
  }

  // 【區塊 C：復網後每 3 秒背景補傳 1 筆 LittleFS 離線快取（Peek -> 成功才 Drop）】
  if (WiFi.status() == WL_CONNECTED &&
      storageGetOfflineCount() > 0 &&
      millis() - lastReplayAttempt > 3000) {
    lastReplayAttempt = millis();
    GateEvent offlineEv;
    if (storagePeekOfflineEvent(offlineEv)) {
      blePauseForWifi();
      delay(80);
      if (sendGateEvent(offlineEv, true)) {
        storageDropFirstOfflineEvent(); // 確認雲端收到後才從 Flash 刪除
      }
      bleResumeAfterWifi();
    }
  }
}
