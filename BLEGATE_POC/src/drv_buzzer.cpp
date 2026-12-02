#include "drv_buzzer.h"
#include <Arduino.h>

// =========================================================================
// 模組內部私有資料（加 static 隱藏，外部檔案無法直接竄改）
// =========================================================================

struct BuzzerStep {
  bool active;              // true = 響 (HIGH), false = 靜音 (LOW)
  unsigned long durationMs; // 該步驟持續時間（毫秒）
};

// 靜態音效節奏表（僅 4 組，零動態記憶體配置）
static const BuzzerStep PAT_SHORT_1[]    = { {true, 60} };
static const BuzzerStep PAT_SHORT_2[]    = { {true, 80},  {false, 80}, {true, 80} };
static const BuzzerStep PAT_LONG_ERROR[] = { {true, 500} };
static const BuzzerStep PAT_ALERT[]      = { {true, 120}, {false, 80} }; // 重複 10 次

struct BuzzerState {
  uint8_t priority = 0;               // 優先權：警報(3) > 錯誤/消音(2) > 一般/開機(1)
  const BuzzerStep* pattern = nullptr;
  size_t stepCount = 0;
  size_t currentStep = 0;
  int repeatRemaining = 0;
  unsigned long stepStartMs = 0;
  bool isPlaying = false;
};

static int s_buzzerPin = -1;
static BuzzerState s_state;
static portMUX_TYPE s_buzzerMux = portMUX_INITIALIZER_UNLOCKED; // 跨核心執行緒安全鎖

// =========================================================================
// FreeRTOS 背景任務：每 10 ms 驅動一次狀態機，完全不受 BLE 與 HTTP 阻塞影響
// =========================================================================
static void buzzerTask(void* pvParameters) {
  for (;;) {
    bool shouldWrite = false;
    bool pinLevel = false;

    taskENTER_CRITICAL(&s_buzzerMux);
    if (s_state.isPlaying && s_state.pattern != nullptr) {
      unsigned long now = millis();
      if (now - s_state.stepStartMs >= s_state.pattern[s_state.currentStep].durationMs) {
        s_state.currentStep++;
        if (s_state.currentStep >= s_state.stepCount) {
          s_state.repeatRemaining--;
          if (s_state.repeatRemaining > 0) {
            s_state.currentStep = 0;
          } else {
            // 音效播放完畢，自動歸零釋放優先權
            s_state.isPlaying = false;
            s_state.priority = 0;
            s_state.pattern = nullptr;
            shouldWrite = true;
            pinLevel = false;
          }
        }
        if (s_state.isPlaying) {
          s_state.stepStartMs = now;
          shouldWrite = true;
          pinLevel = s_state.pattern[s_state.currentStep].active;
        }
      }
    }
    taskEXIT_CRITICAL(&s_buzzerMux);

    if (shouldWrite && s_buzzerPin >= 0) {
      digitalWrite(s_buzzerPin, pinLevel ? HIGH : LOW);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// =========================================================================
// 對外公開函式實作
// =========================================================================

void buzzerInit(int pin) {
  s_buzzerPin = pin;
  if (s_buzzerPin < 0) return;

  pinMode(s_buzzerPin, OUTPUT);
  digitalWrite(s_buzzerPin, LOW);

  // 建立 FreeRTOS 背景任務釘在 Core 1（Stack 2048 bytes 足夠純數位腳位狀態機使用）
  xTaskCreatePinnedToCore(buzzerTask, "BuzzerTask", 2048, NULL, 1, NULL, 1);
}

void stopBuzzer() {
  taskENTER_CRITICAL(&s_buzzerMux);
  s_state.isPlaying = false;
  s_state.priority = 0;
  s_state.pattern = nullptr;
  taskEXIT_CRITICAL(&s_buzzerMux);

  if (s_buzzerPin >= 0) {
    digitalWrite(s_buzzerPin, LOW);
  }
}

void playBuzzer(BuzzerSoundType type) {
  if (s_buzzerPin < 0 || type == SOUND_NONE) return;

  const BuzzerStep* pat = nullptr;
  size_t count = 0;
  int repeat = 1;
  uint8_t newPriority = 1;
  bool forceOverride = false;

  switch (type) {
    case SOUND_SHORT_1:
      pat = PAT_SHORT_1;    count = 1; repeat = 1;  newPriority = 1; break;
    case SOUND_SHORT_2:
      pat = PAT_SHORT_2;    count = 3; repeat = 1;  newPriority = 2; forceOverride = true; break;
    case SOUND_LONG_ERROR:
      pat = PAT_LONG_ERROR; count = 1; repeat = 1;  newPriority = 2; break;
    case SOUND_ALERT:
      pat = PAT_ALERT;      count = 2; repeat = 10; newPriority = 3; break;
    default:
      return;
  }

  taskENTER_CRITICAL(&s_buzzerMux);
  if (s_state.isPlaying && !forceOverride && newPriority < s_state.priority) {
    taskEXIT_CRITICAL(&s_buzzerMux);
    return;
  }
  s_state.pattern = pat;
  s_state.stepCount = count;
  s_state.currentStep = 0;
  s_state.repeatRemaining = repeat;
  s_state.priority = newPriority;
  s_state.stepStartMs = millis();
  s_state.isPlaying = true;
  bool firstActive = pat[0].active;
  taskEXIT_CRITICAL(&s_buzzerMux);

  digitalWrite(s_buzzerPin, firstActive ? HIGH : LOW);
}
