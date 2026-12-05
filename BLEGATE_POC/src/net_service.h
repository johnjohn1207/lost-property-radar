#ifndef NET_SERVICE_H
#define NET_SERVICE_H

#include <Arduino.h>
#include "app_types.h"

// =========================================================================
// 網路通訊與雲端上報服務模組（Wi-Fi 配網 / NTP 校時 / HTTP(S) 上報 / 斷網守護）
// =========================================================================

// 初始化 Wi-Fi（WiFiManager 自動配網）與台灣 UTC+8 NTP 網路校時
void netInit(SystemConfig* cfg,
             const char* serverUrl,
             const char* apiKey,
             int ledPin,
             int maxRetries,
             int wifiMaxDisconnectTicks);

// 每 5 秒執行一次心跳印出與 Wi-Fi 斷線自動重連守護（於 Core 1 loop 呼叫）
void netHeartbeatTick();

// 上報單筆事件（自動處理掛失即時警報、HTTP/HTTPS 切換、失敗轉存 LittleFS）
// isReplay = true 代表為 LittleFS 離線補傳
bool netSendEvent(const GateEvent& ev, bool isReplay);

// 復網後背景定時補傳 LittleFS 離線快取（Peek -> 雲端確認成功才 Drop）
void netReplayOfflineTick(void (*onPauseBle)(), void (*onResumeBle)());

#endif
