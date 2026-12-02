#ifndef APP_TYPES_H
#define APP_TYPES_H

#include <Arduino.h>
#include <stdint.h>

// =========================================================================
// 全系統共用資料契約（所有模組共同遵守的資料結構）
// =========================================================================

// 一筆「待上傳的過閘事件」打包格式（純 POD 型別，支援 FreeRTOS Queue 安全拷貝）
struct GateEvent {
  char itemName[32];   // 物品名稱，例如 "RADAR_KEYS"
  char mac[20];        // 藍牙 MAC 位址，例如 "54:f8:7e:40:fe:bc"
  int rssi;            // 經 1D 卡爾曼濾波平滑後的訊號強度（dBm）
  int rawRssi;         // 觸發當下的原始未濾波訊號強度（dBm）
  uint32_t epochTime;  // 真實事件發生時間（NTP Unix Timestamp；0 代表尚未校時）
};

// 可透過本機 Web 介面動態修改並持久化存進 NVS 的系統設定
struct SystemConfig {
  String gateId;        // 閘門代號，例如 "GATE_02"
  String locationDesc;  // 感應地點，例如 "圖書館 2 樓大門"
  int rssiThreshold;    // 訊號強度門檻（dBm），例如 -55 或 -65
  String lostItemsCsv;  // 掛失物品清單（逗號分隔），例如 "RADAR_LOST,RADAR_WALLET"
};

// 蜂鳴器音效類型列舉（精簡為 4 種直覺反應，零記憶負擔）
enum BuzzerSoundType {
  SOUND_NONE = 0,
  SOUND_SHORT_1,     // 1. 短鳴 1 聲 (60 ms)：一般過閘、感應成功
  SOUND_SHORT_2,     // 2. 短鳴 2 聲 (80/80 ms)：開機就緒、存檔成功、警報解除確認
  SOUND_LONG_ERROR,  // 3. 長鳴 1 聲 (500 ms)：任何異常（斷網、離線暫存、配網提示、驗證失敗）
  SOUND_ALERT        // 4. 急促連鳴 10 聲 (120/80 ms)：唯一緊急事件（偵測到掛失物品）
};

#endif
