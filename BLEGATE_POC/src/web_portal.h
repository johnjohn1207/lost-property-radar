#ifndef WEB_PORTAL_H
#define WEB_PORTAL_H

#include "app_types.h"

// =========================================================================
// 本機 Web 維護介面模組對外介面（免重燒動態調參 + 硬體健康度儀表板）
// =========================================================================

// 啟動 Port 80 網頁伺服器（傳入系統設定參考與 RSSI 變更回呼函式）
void webPortalInit(SystemConfig* cfg, void (*onRssiChanged)(int));

// 需於 Core 1 的 loop() 定期呼叫，處理瀏覽器連線請求
void webPortalHandleClient();

#endif
