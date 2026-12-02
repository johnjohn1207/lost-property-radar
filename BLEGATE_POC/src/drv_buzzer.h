#ifndef DRV_BUZZER_H
#define DRV_BUZZER_H

#include "app_types.h"

// =========================================================================
// 有源蜂鳴器模組對外介面（非阻塞 FreeRTOS 背景任務）
// =========================================================================

// 初始化蜂鳴器腳位並啟動背景任務（pin < 0 時代表未接蜂鳴器，會自動停用）
void buzzerInit(int pin);

// 觸發指定類型的音效（內建優先權搶佔保護，不會阻塞主程式）
void playBuzzer(BuzzerSoundType type);

// 強制中斷目前音效並立即靜音（供日後 PN532 管理員刷卡消音呼叫）
void stopBuzzer();

#endif
