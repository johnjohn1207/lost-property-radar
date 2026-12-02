#include "storage_manager.h"
#include <Preferences.h>
#include <LittleFS.h>
#include <vector>
#include <string.h>

static const char* NVS_NAMESPACE = "radar_cfg";
static const char* OFFLINE_FILE  = "/offline_queue.txt";
static const size_t MAX_OFFLINE_EVENTS = 50; // Flash 保護上限：最多暫存 50 筆離線事件

static bool s_fsReady = false;
static size_t s_offlineCount = 0;

// =========================================================================
// 內部輔助函式：單行序列化 / 反序列化（itemName|mac|rssi|rawRssi|epochTime）
// =========================================================================

static String serializeEvent(const GateEvent& ev) {
  return String(ev.itemName) + "|" +
         String(ev.mac) + "|" +
         String(ev.rssi) + "|" +
         String(ev.rawRssi) + "|" +
         String(ev.epochTime);
}

static bool deserializeEvent(const String& line, GateEvent& outEv) {
  int p1 = line.indexOf('|');
  int p2 = line.indexOf('|', p1 + 1);
  int p3 = line.indexOf('|', p2 + 1);
  int p4 = line.indexOf('|', p3 + 1);
  if (p1 < 0 || p2 < 0 || p3 < 0 || p4 < 0) return false;

  memset(&outEv, 0, sizeof(outEv));
  strncpy(outEv.itemName, line.substring(0, p1).c_str(), sizeof(outEv.itemName) - 1);
  strncpy(outEv.mac, line.substring(p1 + 1, p2).c_str(), sizeof(outEv.mac) - 1);
  outEv.rssi      = line.substring(p2 + 1, p3).toInt();
  outEv.rawRssi   = line.substring(p3 + 1, p4).toInt();
  outEv.epochTime = (uint32_t)strtoul(line.substring(p4 + 1).c_str(), nullptr, 10);
  return true;
}

static size_t countOfflineLines() {
  if (!s_fsReady || !LittleFS.exists(OFFLINE_FILE)) return 0;
  File f = LittleFS.open(OFFLINE_FILE, "r");
  if (!f) return 0;

  size_t count = 0;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.length() > 0) count++;
  }
  f.close();
  return count;
}

// =========================================================================
// 對外公開函式實作
// =========================================================================

bool storageInit(SystemConfig& cfg) {
  // 1. 掛載 LittleFS（true = 若首次使用尚未格式化，自動格式化分割區）
  s_fsReady = LittleFS.begin(true);
  if (!s_fsReady) {
    Serial.println("[儲存模組] LittleFS 掛載失敗，離線續傳功能停用");
  } else {
    s_offlineCount = countOfflineLines();
    Serial.printf("[儲存模組] LittleFS 已就緒（待補傳離線事件: %u 筆）\n", (unsigned int)s_offlineCount);
  }

  // 2. 從 NVS 讀取持久化設定（若 Key 不存在，自動沿用傳入的 config.h 預設值）
  Preferences prefs;
  if (prefs.begin(NVS_NAMESPACE, true)) { // true = 唯讀模式
    cfg.gateId        = prefs.getString("gate_id", cfg.gateId);
    cfg.locationDesc  = prefs.getString("location", cfg.locationDesc);
    cfg.rssiThreshold = prefs.getInt("rssi_th", cfg.rssiThreshold);
    cfg.lostItemsCsv  = prefs.getString("lost_csv", cfg.lostItemsCsv);
    prefs.end();
    Serial.printf("[儲存模組] NVS 設定已載入 -> 閘門: %s | 門檻: %d dBm\n",
                  cfg.gateId.c_str(), cfg.rssiThreshold);
  }
  return s_fsReady;
}

bool storageSaveConfig(const SystemConfig& cfg) {
  Preferences prefs;
  if (!prefs.begin(NVS_NAMESPACE, false)) { // false = 讀寫模式
    return false;
  }
  prefs.putString("gate_id", cfg.gateId);
  prefs.putString("location", cfg.locationDesc);
  prefs.putInt("rssi_th", cfg.rssiThreshold);
  prefs.putString("lost_csv", cfg.lostItemsCsv);
  prefs.end();
  Serial.println("[儲存模組] 新設定已永久寫入 NVS");
  return true;
}

bool storagePushOfflineEvent(const GateEvent& ev) {
  if (!s_fsReady) return false;

  // 若達上限，先淘汰最舊一筆（環形緩衝保護，絕不寫滿 Flash）
  if (s_offlineCount >= MAX_OFFLINE_EVENTS) {
    storageDropFirstOfflineEvent();
  }

  File f = LittleFS.open(OFFLINE_FILE, "a");
  if (!f) return false;
  f.println(serializeEvent(ev));
  f.close();

  s_offlineCount++;
  Serial.printf("[離線快取] 已寫入 Flash 暫存（目前累計 %u 筆）\n", (unsigned int)s_offlineCount);
  return true;
}

bool storagePeekOfflineEvent(GateEvent& outEv) {
  if (!s_fsReady || s_offlineCount == 0 || !LittleFS.exists(OFFLINE_FILE)) return false;

  File f = LittleFS.open(OFFLINE_FILE, "r");
  if (!f) return false;

  bool found = false;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.length() > 0) {
      found = deserializeEvent(line, outEv);
      break;
    }
  }
  f.close();
  return found;
}

bool storageDropFirstOfflineEvent() {
  if (!s_fsReady || !LittleFS.exists(OFFLINE_FILE)) return false;

  File f = LittleFS.open(OFFLINE_FILE, "r");
  if (!f) return false;

  std::vector<String> remaining;
  bool skippedFirst = false;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.length() == 0) continue;
    if (!skippedFirst) {
      skippedFirst = true; // 跳過第一筆（即刪除）
    } else {
      remaining.push_back(line);
    }
  }
  f.close();

  if (remaining.empty()) {
    LittleFS.remove(OFFLINE_FILE);
    s_offlineCount = 0;
  } else {
    File wf = LittleFS.open(OFFLINE_FILE, "w");
    if (!wf) return false;
    for (const auto& l : remaining) {
      wf.println(l);
    }
    wf.close();
    s_offlineCount = remaining.size();
  }
  return true;
}

size_t storageGetOfflineCount() {
  return s_offlineCount;
}
