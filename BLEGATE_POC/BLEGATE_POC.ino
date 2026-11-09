#include <WiFi.h>
#include <WiFiManager.h> 
#include <HTTPClient.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <WiFiClientSecure.h>

// ==========================================
// 1. 網路設定（採用 WiFiManager 動態配網）
// ==========================================
// 雲端接收端點：請填入已部署為「所有人皆可存取」的 Google Apps Script /exec 網址
const char* SERVER_URL = "YOUR_GOOGLE_APPS_SCRIPT_WEB_APP_URL_HERE";

// ==========================================
// 2. 閘門與辨識設定
// ==========================================
const String GATE_ID = "GATE_01";
const String LOCATION_DESC = "圖書館 1 樓大門";
const String TARGET_PREFIX = "RADAR_";           // 核心前綴：支援所有組員廣播標籤
const int RSSI_THRESHOLD = -65;                  // 距離門檻（1 公尺內，dBm）
const unsigned long COOLDOWN_MS = 10000;         // 10 秒防抖冷卻時間
const int LED_PIN = 2;                           // ESP32 板載藍色 LED 腳位

// ==========================================
// 3. 系統變數
// ==========================================
unsigned long lastTriggerTime = 0;
unsigned long lastHeartbeat = 0;
bool shouldSendHttp = false;
String detectedName = "";
String detectedMac = "";
int detectedRssi = 0;

BLEScan* pBLEScan;

// ==========================================
// BLE 掃描回呼類別 (邊緣過濾)
// ==========================================
class MyCallbacks: public BLEAdvertisedDeviceCallbacks {
    void onResult(BLEAdvertisedDevice advertisedDevice) {
      String devName = advertisedDevice.getName().c_str();

      // 1. 身分過濾：名稱以 RADAR_ 開頭判定為目標
      if (!devName.startsWith(TARGET_PREFIX)) return;

      // 2. 距離強度過濾
      int currentRssi = advertisedDevice.getRSSI();
      if (currentRssi < RSSI_THRESHOLD) return;

      // 3. 冷卻時間過濾
      unsigned long currentTime = millis();
      if (currentTime - lastTriggerTime < COOLDOWN_MS) return;

      // 記錄通過事件
      lastTriggerTime = currentTime;
      detectedName = devName;
      detectedMac = advertisedDevice.getAddress().toString().c_str();
      detectedRssi = currentRssi;
      shouldSendHttp = true;
    }
};

void blinkLed() {
  digitalWrite(LED_PIN, HIGH);
  delay(80);
  digitalWrite(LED_PIN, LOW);
  delay(80);
  digitalWrite(LED_PIN, HIGH);
  delay(80);
  digitalWrite(LED_PIN, LOW);
}

// ==========================================
// 雲端資料上報函式 (HTTPS POST + 302 支援)
// ==========================================
void sendGateEvent(String devName, String mac, int rssi) {
  if (WiFi.status() == WL_CONNECTED) {
    WiFiClientSecure client;
    client.setInsecure(); // 略過憑證校驗以最佳化記憶體
    
    HTTPClient http;
    http.setTimeout(8000); // 預留 Google Apps Script 轉址耗時
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS); // 強制跟隨 Google 302 轉址
    
    http.begin(client, SERVER_URL);
    http.addHeader("Content-Type", "application/json");

    String jsonString = "{\"gate_id\":\"" + GATE_ID + "\"," +
                        "\"location\":\"" + LOCATION_DESC + "\"," +
                        "\"item_name\":\"" + devName + "\"," +
                        "\"ble_id\":\"" + mac + "\"," +
                        "\"rssi\":" + String(rssi) + "," +
                        "\"timestamp\":" + String(millis()) + "}";

    Serial.println("\n--- [正在向 Google 試算表發送資料] ---");
    Serial.printf("JSON 內容: %s\n", jsonString.c_str());

    int httpResponseCode = http.POST(jsonString);
    Serial.printf("Google 伺服器回應碼: %d\n", httpResponseCode);
    
    if (httpResponseCode == 200 || httpResponseCode == 302) {
      Serial.println(">>> 成功寫入 Google 試算表！ <<<");
      blinkLed();
    }
    Serial.println("----------------------------------------\n");
    http.end();
  }
}

// ==========================================
// 初始化設置
// ==========================================
void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  // WiFiManager 動態配網：未連線自動啟動名為 Radar-Gate-Setup 之設定熱點
  WiFiManager wm;
  wm.setConfigPortalTimeout(180); // 等待手機連線設定 3 分鐘，逾時自動重開機
  if (!wm.autoConnect("Radar-Gate-Setup")) {
    Serial.println("配網逾時，重新啟動晶片...");
    ESP.restart();
  }
  Serial.println("\nWi-Fi 連線成功！");

  // 初始化藍牙掃描器
  BLEDevice::init("");
  pBLEScan = BLEDevice::getScan();
  pBLEScan->setAdvertisedDeviceCallbacks(new MyCallbacks());
  pBLEScan->setActiveScan(true);
  pBLEScan->setInterval(160);
  pBLEScan->setWindow(80);

  Serial.println("ESP32 閘門已就緒，支援 RADAR_ 多組員自動感應！");
}

// ==========================================
// 主迴圈
// ==========================================
void loop() {
  if (millis() - lastHeartbeat > 5000) {
    Serial.printf("[健康運作中] 剩餘記憶體: %d KB | Wi-Fi 狀態: %s\n", 
                  ESP.getFreeHeap() / 1024, 
                  WiFi.status() == WL_CONNECTED ? "正常" : "中斷");
    lastHeartbeat = millis();
  }

  // 觸發上報時暫停 BLE 掃描，實作射頻避讓
  if (shouldSendHttp) {
    pBLEScan->stop();
    sendGateEvent(detectedName, detectedMac, detectedRssi);
    shouldSendHttp = false;
    pBLEScan->clearResults();
  }

  pBLEScan->start(1, false);
  pBLEScan->clearResults();
  delay(50);
}
