#ifndef DRV_NFC_H
#define DRV_NFC_H

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "app_types.h"

// =========================================================================
// PN512 (I2C 0x28 / VersionReg 0x82) 近距 NFC 讀卡模組對外介面
// =========================================================================

// 初始化 PN512（若未接模組或 0x28 無回應，會安全停用而不卡死主程式）
bool nfcInit(QueueHandle_t eventQueue,
             uint8_t i2cAddr,
             int rstPin,
             const String& adminUid);

// 非阻塞快速輪詢（建議每 100 ms 於 loop() 呼叫一次，單次耗時約 2 ms）
// - 刷到管理員卡：立刻強制中斷蜂鳴器警報並短鳴 2 聲確認
// - 刷到物品標籤：送入 eventQueue 上報雲端（支援斷網 LittleFS 補傳）
void nfcPollOnce();

#endif
