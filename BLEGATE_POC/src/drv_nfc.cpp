#include "drv_nfc.h"
#include "drv_buzzer.h"
#include <Wire.h>
#include <MFRC522_I2C.h>
#include <time.h>
#include <string.h>

static MFRC522_I2C* s_nfc = nullptr;
static QueueHandle_t s_eventQueue = nullptr;
static String s_adminUid = "";
static bool s_nfcReady = false;

static String s_lastUid = "";
static unsigned long s_lastReadMs = 0;
static const unsigned long NFC_COOLDOWN_MS = 3000; // 同張卡片 3 秒防抖

// 將 UID 位元組陣列格式化為大寫冒號字串（例如 "83:A8:BB:33"）
static String formatUid(const byte* uidBytes, byte size) {
  String out = "";
  char buf[4];
  for (byte i = 0; i < size; i++) {
    snprintf(buf, sizeof(buf), "%02X", uidBytes[i]);
    out += buf;
    if (i < size - 1) out += ":";
  }
  return out;
}

bool nfcInit(QueueHandle_t eventQueue,
             uint8_t i2cAddr,
             int rstPin,
             const String& adminUid) {
  s_eventQueue = eventQueue;
  s_adminUid = adminUid;
  s_adminUid.toUpperCase();
  s_adminUid.trim();

  if (rstPin >= 0) {
    pinMode(rstPin, OUTPUT);
    digitalWrite(rstPin, LOW);
    delay(10);
    digitalWrite(rstPin, HIGH);
    delay(100);
  }

  Wire.begin(21, 22);

  // 先測試 I2C 位址是否有回應，未接模組時直接安全略過不卡死
  Wire.beginTransmission(i2cAddr);
  if (Wire.endTransmission() != 0) {
    Serial.printf("[NFC 模組] 未偵測到 0x%02X，自動停用 NFC 功能（純 BLE 模式運作）\n", i2cAddr);
    s_nfcReady = false;
    return false;
  }

  if (s_nfc != nullptr) {
    delete s_nfc;
  }
  s_nfc = new MFRC522_I2C(i2cAddr, (byte)(rstPin >= 0 ? rstPin : 0xFF), &Wire);
  s_nfc->PCD_Init();

  // 【PN512 (0x82) 關鍵必設】寫入 ControlReg (0x0C) = 0x10 切換為 Initiator 主動讀卡模式
  s_nfc->PCD_WriteRegister(s_nfc->ControlReg, 0x10);
  s_nfc->PCD_WriteRegister(s_nfc->TxModeReg, 0x00);
  s_nfc->PCD_WriteRegister(s_nfc->RxModeReg, 0x00);
  s_nfc->PCD_WriteRegister(s_nfc->ModWidthReg, 0x26);
  s_nfc->PCD_AntennaOn();
  s_nfc->PCD_SetAntennaGain(s_nfc->RxGain_max);

  byte ver  = s_nfc->PCD_ReadRegister(s_nfc->VersionReg);
  byte ctrl = s_nfc->PCD_ReadRegister(s_nfc->ControlReg);
  byte tx   = s_nfc->PCD_ReadRegister(s_nfc->TxControlReg);

  Serial.printf("[NFC 模組] PN512 就緒 -> 版本: 0x%02X | Control: 0x%02X | 天線: 0x%02X | 管理員卡: %s\n",
                ver, ctrl, tx, s_adminUid.length() > 0 ? s_adminUid.c_str() : "未設定");
  s_nfcReady = true;
  return true;
}

void nfcPollOnce() {
  if (!s_nfcReady || s_nfc == nullptr) return;

  if (!s_nfc->PICC_IsNewCardPresent()) return;
  if (!s_nfc->PICC_ReadCardSerial()) return;

  String uidStr = formatUid(s_nfc->uid.uidByte, s_nfc->uid.size);
  s_nfc->PICC_HaltA();
  s_nfc->PCD_StopCrypto1();

  unsigned long now = millis();
  if (uidStr == s_lastUid && (now - s_lastReadMs < NFC_COOLDOWN_MS)) {
    return; // 防抖：同張卡 3 秒內不重複觸發
  }
  s_lastUid = uidStr;
  s_lastReadMs = now;

  // 情況 A：刷到授權管理員卡 -> 立刻強制消音並短鳴 2 聲確認
  if (s_adminUid.length() > 0 && uidStr.equalsIgnoreCase(s_adminUid)) {
    Serial.printf("[NFC 管理員] 驗證通過 (%s)，已強制解除警報！\n", uidStr.c_str());
    playBuzzer(SOUND_SHORT_2);
    return;
  }

  // 情況 B：刷到物品標籤（NTAG216 / CUID）-> 打包事件送入 FreeRTOS Queue 上報雲端
  Serial.printf("[NFC 標籤] 感應到物品標籤 UID: %s\n", uidStr.c_str());
  if (s_eventQueue != nullptr) {
    GateEvent ev;
    memset(&ev, 0, sizeof(ev));
    String tagName = "NFC_" + uidStr;
    strncpy(ev.itemName, tagName.c_str(), sizeof(ev.itemName) - 1);
    strncpy(ev.mac, uidStr.c_str(), sizeof(ev.mac) - 1);
    ev.rssi = 0;    // 近距 NFC 感應標記為 0 dBm
    ev.rawRssi = 0;

    time_t nowEpoch = time(nullptr);
    ev.epochTime = (nowEpoch > 1700000000) ? (uint32_t)nowEpoch : 0;

    xQueueSend(s_eventQueue, &ev, 0);
  }
}
