#include <WiFi.h>
#include <WiFiMulti.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>

// ==========================================
// 專案組態設定（請根據部署場域進行替換）
// ==========================================
WiFiMulti wifiMulti;

// 1. 雲端接收端點：請填入已部署為「所有人皆可存取」的 Google Apps Script /exec 網址
const char* SERVER_URL = "YOUR_GOOGLE_APPS_SCRIPT_WEB_APP_URL_HERE";

// 2. 閘門硬體標識
const String GATE_ID = "GATE_01";
const String LOCATION_DESC = "圖書館 1 樓大門";

// 3. 邊緣過濾參數
const String TARGET_PREFIX = "RADAR_"; // 目標追蹤物品之藍牙廣播名稱前綴
const int RSSI_THRESHOLD = -65;        // 感應距離門檻 (dBm，數值越大代表距離越近)
const unsigned long COOLDOWN_MS = 5000; // 同一設備防抖冷卻時間 (毫秒)
#define LED_PIN 2                      // 板載狀態指示燈 (GPIO 2)

// ==========================================
// 全域控制變數
// ==========================================
BLEScan* pBLEScan;
String lastDevMAC = "";
unsigned long lastTriggerTime = 0;

// LED 狀態指示：感應上報成功閃爍 2 次
void blinkLed() {
  digitalWrite(LED_PIN, HIGH);
  delay(100);
  digitalWrite(LED_PIN, LOW);
  delay(100);
  digitalWrite(LED_PIN, HIGH);
  delay(100);
  digitalWrite(LED_PIN, LOW);
}

// ==========================================
// 資料上傳函式 (HTTPS POST + 302 重導向支援)
// ==========================================
void sendGateEvent(String devName, String mac, int rssi) {
  if (WiFi.status() == WL_CONNECTED) {
    WiFiClientSecure client;
    client.setInsecure(); // 略過 SSL 根憑證比對，最佳化單晶片記憶體開銷

    HTTPClient http;
    http.setTimeout(8000); // 預留 Google 雲端轉址耗時
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS); // 強制自動跟隨 Google 302 轉址
    
    http.begin(client, SERVER_URL);
    http.addHeader("Content-Type", "application/json");

    // 打包過閘感應事件資料 (JSON 格式)
    String jsonString = "{\"gate_id\":\"" + GATE_ID + "\"," +
                        "\"location\":\"" + LOCATION_DESC + "\"," +
                        "\"item_name\":\"" + devName + "\"," +
                        "\"ble_id\":\"" + mac + "\"," +
                        "\"rssi\":" + String(rssi) + "," +
                        "\"timestamp\":" + String(millis()) + "}";

    Serial.println("\n--- [正在向雲端伺服器發送過閘資料] ---");
    Serial.printf("JSON 內容: %s\n", jsonString.c_str());

    int httpResponseCode = http.POST(jsonString);
    Serial.printf("伺服器回應碼: %d\n", httpResponseCode);
    
    if (httpResponseCode == 200 || httpResponseCode == 302) {
      Serial.println(">>> 成功寫入雲端試算表！ <<<");
      blinkLed();
    }
    Serial.println("----------------------------------------\n");

    http.end();
  } else {
    Serial.println("[警告] Wi-Fi 連線中斷，取消本次上傳。");
  }
}

// ==========================================
// BLE 掃描回呼類別 (邊緣過濾核心邏輯)
// ==========================================
class MyAdvertisedDeviceCallbacks: public BLEAdvertisedDeviceCallbacks {
    void onResult(BLEAdvertisedDevice advertisedDevice) {
      if (advertisedDevice.haveName()) {
        String devName = advertisedDevice.getName().c_str();
        
        // 邊緣過濾 1：前綴匹配過濾雜訊裝置
        if (devName.startsWith(TARGET_PREFIX)) {
          int rssi = advertisedDevice.getRSSI();
          String mac = advertisedDevice.getAddress().toString().c_str();

          // 邊緣過濾 2：訊號門檻與防抖冷卻
          if (rssi >= RSSI_THRESHOLD) {
            unsigned long now = millis();
            if (mac != lastDevMAC || (now - lastTriggerTime > COOLDOWN_MS)) {
              lastDevMAC = mac;
              lastTriggerTime = now;

              Serial.println("==================================");
              Serial.printf("[過閘觸發] 物品: %s | MAC: %s | RSSI: %d dBm\n", devName.c_str(), mac.c_str(), rssi);
              Serial.println("==================================");

              // 射頻天線避讓：暫停 BLE 掃描以確保單晶片 Wi-Fi 封包順暢傳送
              pBLEScan->stop();
              sendGateEvent(devName, mac, rssi);
              pBLEScan->start(0, nullptr, false);
            }
          }
        }
      }
    }
};

// ==========================================
// 初始化設置
// ==========================================
void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  // 註冊 Wi-Fi 多熱點（可依組員環境自由增減）
  wifiMulti.addAP("YOUR_PRIMARY_WIFI_SSID", "YOUR_PRIMARY_WIFI_PASSWORD");
  wifiMulti.addAP("YOUR_BACKUP_WIFI_SSID", "YOUR_BACKUP_WIFI_PASSWORD");

  Serial.println("\n[啟動] 連線 Wi-Fi 中...");
  while (wifiMulti.run() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.printf("\n[連線成功] 本機 IP: %s\n", WiFi.localIP().toString().c_str());

  // 初始化 BLE 掃描器
  BLEDevice::init("");
  pBLEScan = BLEDevice::getScan();
  pBLEScan->setAdvertisedDeviceCallbacks(new MyAdvertisedDeviceCallbacks());
  pBLEScan->setActiveScan(true);
  pBLEScan->setInterval(160); // 占空比 50%（每 100 毫秒掃描 50 毫秒），兼顧 Wi-Fi 連線維護
  pBLEScan->setWindow(80);

  Serial.println("[系統就緒] 閘門掃描啟動中，等待標籤經過...");
  pBLEScan->start(0, nullptr, false);
}

void loop() {
  // 自動維護 Wi-Fi 連線狀態
  if (wifiMulti.run() != WL_CONNECTED) {
    delay(1000);
  }
}
