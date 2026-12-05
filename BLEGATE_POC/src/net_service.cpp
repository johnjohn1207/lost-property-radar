#include "net_service.h"
#include "drv_buzzer.h"
#include "storage_manager.h"

#include <WiFi.h>
#include <WiFiManager.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <esp_task_wdt.h>
#include <time.h>

static SystemConfig* s_cfg = nullptr;
static const char* s_serverUrl = "";
static const char* s_apiKey = "";
static int s_ledPin = 2;
static int s_maxRetries = 2;
static int s_wifiMaxDisconnectTicks = 12;

static unsigned long s_lastHeartbeat = 0;
static unsigned long s_lastReplayAttempt = 0;
static int s_wifiDisconnectTicks = 0;

// =========================================================================
// 內部輔助函式
// =========================================================================

static void blinkLed() {
  if (s_ledPin < 0) return;
  digitalWrite(s_ledPin, HIGH);
  delay(80);
  digitalWrite(s_ledPin, LOW);
  delay(80);
  digitalWrite(s_ledPin, HIGH);
  delay(80);
  digitalWrite(s_ledPin, LOW);
}

// 依據 sysConfig.lostItemsCsv（逗號分隔）比對物品名稱或 MAC 是否處於掛失名單
static bool isLostTarget(const GateEvent& ev) {
  if (s_cfg == nullptr) return false;
  String targetName = String(ev.itemName);
  String targetMac  = String(ev.mac);
  targetName.trim();
  targetMac.trim();

  String csv = s_cfg->lostItemsCsv;
  int start = 0;
  while (start <= csv.length()) {
    int comma = csv.indexOf(',', start);
    String token = (comma == -1) ? csv.substring(start) : csv.substring(start, comma);
    token.trim();
    if (token.length() > 0 &&
        (token.equalsIgnoreCase(targetName) || token.equalsIgnoreCase(targetMac))) {
      return true;
    }
    if (comma == -1) break;
    start = comma + 1;
  }
  return false;
}

// 單次 HTTP / HTTPS POST（依網址前綴自動切換 WiFiClientSecure 與標準 WiFiClient）
static bool postEventOnce(const String& jsonString) {
  HTTPClient http;
  http.setTimeout(10000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);

  bool isHttps = String(s_serverUrl).startsWith("https://");
  int httpResponseCode = -1;

  if (isHttps) {
    WiFiClientSecure client;
    client.setInsecure();
    http.begin(client, s_serverUrl);
    http.addHeader("Content-Type", "application/json");
    if (strlen(s_apiKey) > 0) {
      http.addHeader("Authorization", String("Bearer ") + s_apiKey);
    }
    httpResponseCode = http.POST(jsonString);
    http.end();
  } else {
    WiFiClient client;
    http.begin(client, s_serverUrl);
    http.addHeader("Content-Type", "application/json");
    if (strlen(s_apiKey) > 0) {
      http.addHeader("Authorization", String("Bearer ") + s_apiKey);
    }
    httpResponseCode = http.POST(jsonString);
    http.end();
  }

  Serial.printf("伺服器回應碼: %d\n", httpResponseCode);
  if (httpResponseCode == 200 || httpResponseCode == 201 || httpResponseCode == 302) {
    return true;
  }
  Serial.printf("上傳失敗，錯誤原因: %s\n", http.errorToString(httpResponseCode).c_str());
  return false;
}

// =========================================================================
// 對外公開函式實作
// =========================================================================

void netInit(SystemConfig* cfg,
             const char* serverUrl,
             const char* apiKey,
             int ledPin,
             int maxRetries,
             int wifiMaxDisconnectTicks) {
  s_cfg = cfg;
  s_serverUrl = serverUrl;
  s_apiKey = apiKey;
  s_ledPin = ledPin;
  s_maxRetries = maxRetries;
  s_wifiMaxDisconnectTicks = wifiMaxDisconnectTicks;

  WiFi.setSleep(false);

  WiFiManager wm;
  wm.setConfigPortalTimeout(180);
  wm.setAPCallback([](WiFiManager* myWiFiManager) {
    playBuzzer(SOUND_LONG_ERROR);
  });

  String apName = "Radar-Setup-" + s_cfg->gateId;
  Serial.printf("啟動配網熱點: %s\n", apName.c_str());
  if (!wm.autoConnect(apName.c_str())) {
    Serial.println("配網逾時，重新啟動晶片...");
    ESP.restart();
  }

  Serial.printf("\n[%s] Wi-Fi 連線成功！IP: %s\n",
                s_cfg->gateId.c_str(), WiFi.localIP().toString().c_str());

  // 啟動台灣 UTC+8 背景 NTP 網路校時
  configTime(8 * 3600, 0, "pool.ntp.org", "time.google.com");
}

void netHeartbeatTick() {
  if (millis() - s_lastHeartbeat <= 5000) return;
  s_lastHeartbeat = millis();

  bool isConnected = (WiFi.status() == WL_CONNECTED);
  Serial.printf("[%s 健康運作中] IP: %s | 剩餘記憶體: %d KB | 離線快取: %u | Wi-Fi: %s\n",
                s_cfg->gateId.c_str(),
                WiFi.localIP().toString().c_str(),
                ESP.getFreeHeap() / 1024,
                (unsigned int)storageGetOfflineCount(),
                isConnected ? "正常" : "中斷");

  if (!isConnected) {
    s_wifiDisconnectTicks++;
    if (s_wifiDisconnectTicks == 1) {
      playBuzzer(SOUND_LONG_ERROR);
    }
    Serial.printf("[Wi-Fi 守護] 偵測到斷線（第 %d/%d 次），嘗試自動重連...\n",
                  s_wifiDisconnectTicks, s_wifiMaxDisconnectTicks);
    WiFi.reconnect();

    if (s_wifiDisconnectTicks >= s_wifiMaxDisconnectTicks) {
      Serial.println("[Wi-Fi 守護] 斷線超過 60 秒無法恢復，重新啟動晶片...");
      ESP.restart();
    }
  } else {
    s_wifiDisconnectTicks = 0;
  }
}

bool netSendEvent(const GateEvent& ev, bool isReplay) {
  bool lost = isLostTarget(ev);

  // 【即時邊緣回饋】一偵測到過閘立刻響鈴（不等網路來回）
  if (!isReplay) {
    if (lost) {
      Serial.println(">>> [警報] 偵測到已掛失物品！立即現場攔截 <<<");
      playBuzzer(SOUND_ALERT);
    } else {
      playBuzzer(SOUND_SHORT_1);
    }
  }

  // 斷網保護：直接轉存 LittleFS 等待復網補傳
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[離線保護] Wi-Fi 未連線，改存 LittleFS 等待復網補傳");
    if (!isReplay) {
      storagePushOfflineEvent(ev);
      if (!lost) playBuzzer(SOUND_LONG_ERROR);
    }
    return false;
  }

  unsigned long ts = (ev.epochTime > 0) ? ev.epochTime : millis();
  String jsonString = "{\"gate_id\":\"" + s_cfg->gateId + "\"," +
                      "\"location\":\"" + s_cfg->locationDesc + "\"," +
                      "\"item_name\":\"" + String(ev.itemName) + "\"," +
                      "\"ble_id\":\"" + String(ev.mac) + "\"," +
                      "\"rssi\":" + String(ev.rssi) + "," +
                      "\"timestamp\":" + String(ts) + "}";

  Serial.printf("\n--- [%s] ---\n", isReplay ? "離線補傳事件" : "即時過閘事件");
  Serial.printf("閘門: %s | 濾波 RSSI: %d dBm (原始: %d dBm) | 時間戳: %lu\n",
                s_cfg->gateId.c_str(), ev.rssi, ev.rawRssi, ts);
  Serial.printf("JSON 內容: %s\n", jsonString.c_str());

  bool success = false;
  for (int attempt = 1; attempt <= s_maxRetries; attempt++) {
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
    blinkLed();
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

void netReplayOfflineTick(void (*onPauseBle)(), void (*onResumeBle)()) {
  if (WiFi.status() != WL_CONNECTED) return;
  if (storageGetOfflineCount() == 0) return;
  if (millis() - s_lastReplayAttempt <= 3000) return;

  s_lastReplayAttempt = millis();
  GateEvent offlineEv;
  if (storagePeekOfflineEvent(offlineEv)) {
    if (onPauseBle) onPauseBle();
    delay(80);
    if (netSendEvent(offlineEv, true)) {
      storageDropFirstOfflineEvent(); // 確認雲端收到後才從 Flash 刪除
    }
    if (onResumeBle) onResumeBle();
  }
}
