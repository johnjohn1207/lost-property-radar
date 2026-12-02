#ifndef DRV_BLE_H
#define DRV_BLE_H

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "app_types.h"

// =========================================================================
// NimBLE 2.x + 1D 卡爾曼濾波 + FreeRTOS Core 0 獨立感測任務對外介面
// =========================================================================

// 初始化 NimBLE 掃描器並於 Core 0 啟動獨立掃描任務
// 命中事件會自動透過 eventQueue 跨核傳送給 Core 1 的網路任務
void bleInit(QueueHandle_t eventQueue,
             const String& targetPrefix,
             int rssiThreshold,
             int confirmHits,
             unsigned long confirmWindowMs,
             unsigned long cooldownMs);

// 通知 Core 0 暫停 BLE 掃描，將 2.4 GHz 天線讓給 Core 1 執行 HTTPS 上傳
void blePauseForWifi();

// HTTPS 上傳完成後，通知 Core 0 恢復 BLE 掃描
void bleResumeAfterWifi();

// 執行期間動態更新 RSSI 門檻（供 Web 維護頁免重燒即時生效）
void bleSetRssiThreshold(int newThreshold);

#endif
