#ifndef STORAGE_MANAGER_H
#define STORAGE_MANAGER_H

#include "app_types.h"

// =========================================================================
// 持久化儲存模組對外介面（NVS 系統參數 + LittleFS 斷網離線佇列）
// =========================================================================

// 掛載 LittleFS 並從 NVS 載入設定（首次開機若 NVS 無資料，則保留傳入的出廠預設值）
bool storageInit(SystemConfig& cfg);

// 將系統設定永久寫入 ESP32 NVS（斷電重啟不消失）
bool storageSaveConfig(const SystemConfig& cfg);

// 斷網或上傳失敗時，將事件存入 LittleFS（超過上限時自動淘汰最舊一筆，實作環形緩衝）
bool storagePushOfflineEvent(const GateEvent& ev);

// 偷看離線佇列中的第一筆事件（不刪除，必須等雲端確認收到 200/302 才呼叫 Drop）
bool storagePeekOfflineEvent(GateEvent& outEv);

// 刪除離線佇列中的第一筆事件（補傳成功後呼叫）
bool storageDropFirstOfflineEvent();

// 取得目前暫存在 Flash 中的離線事件筆數
size_t storageGetOfflineCount();

#endif
