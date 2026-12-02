#include "drv_ble.h"
#include "filter_rssi.h"
#include <NimBLEDevice.h>
#include <esp_task_wdt.h>
#include <map>
#include <string.h>
#include <time.h>

// =========================================================================
// 模組內部私有狀態（完全封裝在 Core 0 掃描模組內）
// =========================================================================

struct HitTracker {
  int count;
  unsigned long firstHitTime;
};

static QueueHandle_t s_eventQueue = nullptr;
static String s_targetPrefix = "RADAR_";
static volatile int s_rssiThreshold = -55; // volatile 支援 Core 1 網頁動態修改後 Core 0 即時讀取
static int s_confirmHits = 2;
static unsigned long s_confirmWindowMs = 3000;
static unsigned long s_cooldownMs = 10000;

static std::map<String, unsigned long> s_deviceCooldowns;
static std::map<String, HitTracker> s_hitTrackers;
static std::map<String, RssiKalmanFilter> s_rssiFilters; // 各物品獨立的 1D 卡爾曼濾波器

static NimBLEScan* s_pBLEScan = nullptr;
static volatile bool s_pausedForWifi = false; // 跨核暫停旗標（volatile 防止編譯器快取優化）

// =========================================================================
// NimBLE 2.x 掃描回呼類別（執行於 BLE 掃描上下文）
// =========================================================================
class RadarScanCallbacks : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice* advertisedDevice) override {
    if (advertisedDevice == nullptr || s_eventQueue == nullptr) return;
    if (!advertisedDevice->haveName()) return;

    String devName = advertisedDevice->getName().c_str();

    // 【第 1 關：名稱前綴過濾】
    if (!devName.startsWith(s_targetPrefix)) return;

    // 【第 2 關：1D 卡爾曼濾波 + 訊號強度（距離）過濾】
    int rawRssi = advertisedDevice->getRSSI();
    float filteredFloat = s_rssiFilters[devName].update((float)rawRssi);
    int filteredRssi = (int)roundf(filteredFloat);

    if (filteredRssi < s_rssiThreshold) return;

    unsigned long currentTime = millis();

    // 【第 3 關：獨立冷卻時間過濾】
    auto coolIt = s_deviceCooldowns.find(devName);
    if (coolIt != s_deviceCooldowns.end() && (currentTime - coolIt->second < s_cooldownMs)) {
      return;
    }

    // 【第 4 關：連續命中抗抖動確認】
    auto hitIt = s_hitTrackers.find(devName);
    if (hitIt == s_hitTrackers.end() || (currentTime - hitIt->second.firstHitTime > s_confirmWindowMs)) {
      HitTracker tracker;
      tracker.count = 1;
      tracker.firstHitTime = currentTime;
      s_hitTrackers[devName] = tracker;
    } else {
      hitIt->second.count++;
    }

    if (s_hitTrackers[devName].count < s_confirmHits) {
      return;
    }

    // 【4 關全部通過：打包 POD 結構體並送進 FreeRTOS Queue】
    s_hitTrackers.erase(devName);
    s_deviceCooldowns[devName] = currentTime;

    // 長期運作記憶體清理保護（防止 24 小時運行字典無限增長）
    if (s_deviceCooldowns.size() > 50) {
      for (auto iter = s_deviceCooldowns.begin(); iter != s_deviceCooldowns.end(); ) {
        if (currentTime - iter->second >= s_cooldownMs) {
          iter = s_deviceCooldowns.erase(iter);
        } else {
          ++iter;
        }
      }
    }
    if (s_rssiFilters.size() > 50) {
      for (auto iter = s_rssiFilters.begin(); iter != s_rssiFilters.end(); ) {
        if (currentTime - iter->second.getLastUpdateMs() > 60000) {
          iter = s_rssiFilters.erase(iter);
        } else {
          ++iter;
        }
      }
    }

    GateEvent ev;
    memset(&ev, 0, sizeof(ev));
    strncpy(ev.itemName, devName.c_str(), sizeof(ev.itemName) - 1);
    strncpy(ev.mac, advertisedDevice->getAddress().toString().c_str(), sizeof(ev.mac) - 1);
    ev.rssi = filteredRssi;
    ev.rawRssi = rawRssi;

    // 紀錄過閘當下的真實 Unix 時間戳（已校時則 > 1700000000，否則記為 0）
    time_t nowEpoch = time(nullptr);
    ev.epochTime = (nowEpoch > 1700000000) ? (uint32_t)nowEpoch : 0;

    // 非阻塞推入 FreeRTOS Queue（佇列滿時直接略過，絕不卡住 BLE 回呼）
    xQueueSend(s_eventQueue, &ev, 0);
  }
};

static RadarScanCallbacks s_scanCallbacks;

// =========================================================================
// Core 0 獨立感測任務（專責 NimBLE 掃描 + 硬體看門狗餵狗）
// =========================================================================
static void bleScanTask(void* pvParameters) {
  // 將本任務加入 ESP32 硬體看門狗監控（若卡死超過逾時秒數自動重啟自救）
  esp_task_wdt_add(NULL);

  for (;;) {
    esp_task_wdt_reset(); // 每次循環先餵狗，證明 Core 0 運作正常

    if (s_pausedForWifi) {
      // Wi-Fi 正在上傳 HTTPS，Core 0 短暫休眠讓出 2.4 GHz 天線
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }

    if (s_pBLEScan != nullptr) {
      // 執行 1000 ms 主動掃描（NimBLE 2.x 單位為毫秒）
      s_pBLEScan->getResults(1000, false);
      s_pBLEScan->clearResults();
    }

    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

// =========================================================================
// 對外公開函式實作
// =========================================================================

void bleInit(QueueHandle_t eventQueue,
             const String& targetPrefix,
             int rssiThreshold,
             int confirmHits,
             unsigned long confirmWindowMs,
             unsigned long cooldownMs) {
  s_eventQueue = eventQueue;
  s_targetPrefix = targetPrefix;
  s_rssiThreshold = rssiThreshold;
  s_confirmHits = confirmHits;
  s_confirmWindowMs = confirmWindowMs;
  s_cooldownMs = cooldownMs;

  NimBLEDevice::init("");
  s_pBLEScan = NimBLEDevice::getScan();
  s_pBLEScan->setScanCallbacks(&s_scanCallbacks, true); // true = 開啟重複封包回呼，0.3 秒內完成連續命中確認
  s_pBLEScan->setActiveScan(true);
  s_pBLEScan->setMaxResults(0); // 零快取模式，極致節省 RAM
  s_pBLEScan->setInterval(100);
  s_pBLEScan->setWindow(50);

  // 建立 FreeRTOS 任務釘在 Core 0（Stack 4096 bytes 足夠 NimBLE 與 map 操作）
  xTaskCreatePinnedToCore(bleScanTask, "BleScanTask", 4096, NULL, 1, NULL, 0);
}

void blePauseForWifi() {
  s_pausedForWifi = true;
  if (s_pBLEScan != nullptr) {
    s_pBLEScan->stop();
    s_pBLEScan->clearResults();
  }
}

void bleResumeAfterWifi() {
  s_pausedForWifi = false;
}

void bleSetRssiThreshold(int newThreshold) {
  s_rssiThreshold = newThreshold;
}
