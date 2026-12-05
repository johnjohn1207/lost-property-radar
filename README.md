# 失物雷達（Lost Property Radar）定點雙模感應閘門韌體

本專案為場域型遺失物動向追蹤與主動攔截系統之邊緣硬體感應端（Edge Firmware）。以低成本 **ESP32-WROOM-32D** 結合 **BLE（低功耗藍牙）** 與 **NFC / RFID（PN512）** 雙模架構，部署於校園出入口、圖書館或走廊節點作為「定點感應閘門」，支援 1 公尺內無感過閘追蹤、掛失物現場聲光攔截、管理員刷卡消音、斷網本地快取補傳，以及免重燒本機 Web 維護介面。

---

## 一、系統核心架構與工程亮點

1. **底層協定棧優化（Bluedroid 遷移至 NimBLE 2.6.0）**：
   * 捨棄肥大的 ESP32 預設 Bluedroid 協定棧，改用精簡版 `NimBLE-Arduino (v2.6.0)` 並啟用 `setMaxResults(0)` 零快取即時過濾。
   * **實測效能提升**：在同時運行 Wi-Fi、WebServer、LittleFS 與 PN512 的情況下，開機常駐剩餘 Heap 記憶體由原本 **65 KB 提升至 97 KB**，徹底消除 HTTPS TLS 握手失敗問題。
2. **FreeRTOS 雙核心非阻塞排程**：
   * **Core 0（感測核心）**：專責 NimBLE 掃描、1D 卡爾曼濾波與 4 關邊緣過濾，透過純 POD 結構體寫入 FreeRTOS `Queue` 跨核傳遞（避免 `String` 淺拷貝崩潰）。
   * **Core 1（通訊與致動核心）**：專責 Wi-Fi 守護、NTP 校時、HTTP / HTTPS 自動切換上報、LittleFS 離線補傳、PN512 輪詢與獨立的 10 ms 蜂鳴器背景狀態機。
   * 掛載 30 秒 ESP32 硬體看門狗（`esp_task_wdt`），防範長期運作當機。
3. **邊緣訊號處理（1D 卡爾曼濾波 + 4 關過濾）**：
   * 前綴過濾（`RADAR_`）→ 1D 卡爾曼濾波平滑 RSSI 抖動與門檻判定 → 獨立冷卻防抖（10 秒）→ 連續命中確認。
4. **工業級離線韌性（Zero Data Loss）**：
   * **UTC+8 NTP 校時**：每筆事件自帶真實 Unix Timestamp。
   * **LittleFS 斷網環形緩衝（上限 50 筆）**：斷網或上傳失敗時寫入內部 Flash，復網後採 `Peek → 確認收到 200 / 302 才 Drop` 兩段式自動補傳；斷網期間掛失物經過依然現場即時鳴笛攔截。
   * **NVS 動態參數 + 本機 Web 維護頁（Port 80）**：手機連上閘門 IP 即可免重燒動態修改 `GATE_ID`、地點名稱、RSSI 門檻與掛失清單，斷電重啟永久保留。
5. **雙模硬體整合（BLE + PN512 NFC）**：
   * BLE 負責 1 公尺內無感移動過閘；PN512 負責 2 cm 內接觸式管理員白卡強制消音與 NTAG216 物品標籤刷卡上報。

---

## 二、專案目錄結構（Arduino 官方 `src/` 分層）

```text
失物雷達/
├── BLEGATE_POC/
│   ├── BLEGATE_POC.ino          # 主控總指揮入口（101 行，僅負責模組組裝與排程）
│   ├── config.example.h.txt     # 去敏設定範本（複製改名為 config.h 後填入實際網址與卡號）
│   ├── GoogleAppsScript.js      # 雲端試算表自動寫入腳本（支援台灣 UTC+8 時區）
│   └── src/                     # 底層模組封裝目錄（Arduino IDE 自動遞迴編譯）
│       ├── app_types.h          # 共用資料契約（純 POD GateEvent、SystemConfig、4 種音效列舉）
│       ├── filter_rssi.h        # 純數學 1D 卡爾曼濾波器（Header-Only）
│       ├── drv_ble.h / .cpp     # Core 0 NimBLE 2.6.0 掃描與 4 關過濾任務
│       ├── drv_nfc.h / .cpp     # PN512 (I2C 0x28 / 0x82) 管理員消音與標籤讀卡模組
│       ├── drv_buzzer.h / .cpp  # Core 1 FreeRTOS 非阻塞有源蜂鳴器狀態機
│       ├── net_service.h / .cpp # Wi-Fi 配網守護、NTP 校時、HTTP/HTTPS 上報與補傳
│       ├── storage_manager.h / .cpp # NVS 參數持久化與 LittleFS 離線快取佇列
│       └── web_portal.h / .cpp  # 本機 Port 80 RWD 維護網頁
├── dashboard.html               # 本地端可視化監控中心儀表板（離線原型展示）
├── .gitignore                   # 排除本機敏感組態 config.h 與暫存檔
└── README.md                    # 專案工程規格、接線表與部署說明
```

---

## 三、硬體物料清單（BOM）與免麵包板接線表

### 1. 所需零件（單一雙模閘門節點）

| 零件名稱 | 規格說明 | 數量 |
| :--- | :--- | :--- |
| 微控制器 | ESP32-WROOM-32D（30-pin DevKit v1，CP2102） | 1 |
| NFC / RFID 讀卡模組 | HW-147C V0.0.1（板載 NXP PN512 v2.0，I2C 位址 `0x28`、`VersionReg = 0x82`） | 1 |
| 蜂鳴器模組 | BZR-02 高電位動作有源蜂鳴器模組（3-pin，內建電晶體驅動） | 1 |
| 連接線 | 20 cm 母對母彩虹杜邦線（免麵包板直連） | 8 條 |
| 授權管理員卡 | 13.56 MHz Mifare IC 白卡（4 bytes UID） | 1 |
| 待尋物品標籤 | NTAG216 抗金屬 NFC 貼紙（7 bytes UID）或 BLE 廣播器 | 數張 |
| 電源線 | Micro-USB 5V / 1A 資料傳輸與供電線 | 1 |

### 2. PN512（HW-147C）撥碼開關設定

使用 I2C 模式前，請先撕除板載 2 位元紅色撥碼開關（`SW1`）保護膜並依下列位置撥妥（切換後需重新上電生效）：
* **開關 1（`SEL0`）**：撥向 **`ON`** 側（`1`）
* **開關 2（`SEL1`）**：維持在 **`OFF`** 側（`0`）

### 3. 完整免麵包板 Pinout 接線對照表（30-pin ESP32）

善用 30-pin ESP32 上下排各自獨立的電源與接地腳位，全部以母對母杜邦線直連，零腳位衝突：

#### A. PN512 模組接線（5 條，全接 ESP32 下排）

| PN512 腳位（正面 / 背面） | ESP32 下排針腳 | 說明 |
| :--- | :--- | :--- |
| **`VCC`** | **`3V3`** | 必須接 3.3V，嚴禁接 5V |
| **`GND`** | **`GND`** | 下排共地 |
| **`SDA`**（背面標 `RXD`） | **`D21`**（`GPIO 21`） | ESP32 預設 I2C 資料線 |
| **`SCL`**（背面標 `TXD`） | **`D22`**（`GPIO 22`） | ESP32 預設 I2C 時脈線 |
| **`RST`**（8-pin 側最左） | **`D4`**（`GPIO 4`） | 硬體重置腳，供開機喚醒 PN512 |

#### B. BZR-02 有源蜂鳴器模組接線（3 條）

| BZR-02 針腳 | ESP32 針腳位置 | 說明 |
| :--- | :--- | :--- |
| **`VCC`**（或 `+`） | **上排最左邊 `VIN`** | 5V 供電，不與 PN512 搶下排 `3V3` 且音量更大 |
| **`GND`**（或 `-`） | **上排左起第 2 根 `GND`** | 上排獨立共地 |
| **`I/O`**（或 `SIG` / `IN`） | **下排 `D18`**（`GPIO 18`） | 高電位觸發訊號線（`BUZZER_PIN = 18`） |

> **工程註記（HW-147C / PN512 `0x82`）**：此模組實測 I2C 位址為 `0x28`、版本暫存器 `0x37` 為 `0x82`（NXP PN512 v2.0）。與標準 MFRC522 不同，PN512 開機預設處於被動卡片模擬模式，`drv_nfc.cpp` 已自動寫入 `ControlReg (0x0C) = 0x10` 切換為 `Initiator` 主動讀卡模式。若第二台節點未安裝 PN512，開機會自動略過並維持純 BLE 運作。

---

## 四、蜂鳴器聲學狀態規格（4 種直覺反應）

| 音效名稱 | 鳴響節奏 | 觸發情境 |
| :--- | :--- | :--- |
| `SOUND_SHORT_1` | 短鳴 1 聲（`60 ms`） | 一般物品過閘、NTAG216 刷卡感應（靠近瞬間即時回饋） |
| `SOUND_SHORT_2` | 短鳴 2 聲（`80 / 80 ms`） | 開機連網就緒、網頁儲存 NVS 成功、管理員白卡強制消音確認 |
| `SOUND_LONG_ERROR` | 長鳴 1 聲（`500 ms`） | 所有異常（進入配網熱點、Wi-Fi 首次斷線、斷網轉入離線快取） |
| `SOUND_ALERT` | 急促連鳴 10 聲（`120 / 80 ms`） | **最高優先權**：偵測到掛失清單內之目標物品（可隨時刷白卡強制中斷） |

---

## 五、快速開始指南

### 第一步：雲端接收端建置（Google 試算表，或改接團隊自建 HTTP API）

1. 新增一份 Google 試算表，命名為「**失物雷達過閘記錄**」。
2. 設定第一列標題欄位：
   * `A1: 閘門代號`、`B1: 感應地點`、`C1: 物品名稱`、`D1: MAC 位址`、`E1: 訊號強度 (dBm)`、`F1: 過閘時間`
3. 點選頂端選單 **`擴充功能` -> `Apps Script`**，貼入 `BLEGATE_POC/GoogleAppsScript.js` 並存檔。
4. 點選右上角 **`部署` -> `新增部署作業`**：類型選「**網頁應用程式**」、執行身分選「**我**」、誰可以存取選「**所有人（Anyone）**」。
5. 複製結尾為 **`/exec`** 的網址。

### 第二步：安裝 Arduino IDE 相依函式庫與設定檔

1. 開啟 Arduino IDE「**程式庫管理員（Library Manager）**」，依序安裝以下 **3 個必要程式庫**：
   * **`WiFiManager`**（作者 `tzapu`）
   * **`NimBLE-Arduino`**（作者 `h2zero`，**請安裝 `2.6.0` 或 2.x 版本**，與 1.4.x 語法不相容）
   * **`MFRC522_I2C`**（作者 `arozcan`）
2. 將 `BLEGATE_POC/config.example.h.txt` 複製一份並重新命名為 **`BLEGATE_POC/config.h`**，填入你的 `SERVER_URL` 與管理員白卡 `ADMIN_CARD_UID`（`config.h` 受 `.gitignore` 保護不會被推上 GitHub）。
3. **Arduino IDE 編譯設定**：
   * **開發板**：`ESP32 Dev Module`
   * **Partition Scheme**：選取 **`Huge APP (3MB No OTA/1MB SPIFFS)`** 或 **`Default 4MB with spiffs`**（需包含 SPIFFS / LittleFS 分割區供離線快取使用）
   * **序列埠速率**：`115200 baud`
4. 開啟 `BLEGATE_POC/BLEGATE_POC.ino` 點擊「上傳」。開機首次連網會自動開啟 `Radar-Setup-GATE_01` 配網熱點供手機輸入 Wi-Fi 帳密。

---

## 六、雙模測試驗證方式

1. **開機與維護頁驗證**：連網後聽到短鳴 2 聲，用同區網手機開啟序列埠印出的 `http://192.168.x.x` 維護頁，確認剩餘記憶體、NTP 台灣時間，並可動態修改 `GATE_ID` 與掛失清單。
2. **BLE 一般過閘**：手機安裝 **`nRF Connect for Mobile`**，於 `Advertiser` 廣播 `RADAR_TEST` 靠近 ESP32（30 cm 內），0.5 秒內應短鳴 1 聲、藍燈閃爍 2 下並寫入雲端。
3. **掛失攔截 + 管理員白卡消音**：廣播 `RADAR_LOST`（或於維護頁按「試聽：掛失警報」）觸發急促連鳴 10 聲；趁警報響起時將授權 IC 白卡貼上 PN512 背面，警報應立即中斷並轉為短鳴 2 聲。
4. **NFC 標籤刷卡上報**：將 NTAG216 貼紙平貼 PN512 背面，應短鳴 1 聲並上報 `NFC_<UID>`（`rssi = 0` 代表接觸式近場感應）。

---

## 七、資料通訊規格書（API Specification）

提供軟體組與後端資料庫串接之標準 JSON Payload 規範（已支援 `http://` 與 `https://` 自動切換）：

* **傳輸協定**：HTTP / HTTPS POST
* **Content-Type**：`application/json`
* **資料結構範例**：
  ```json
  {
    "gate_id": "GATE_01",
    "location": "圖書館 1 樓大門",
    "item_name": "RADAR_XAIOMI15",
    "ble_id": "54:f8:7e:40:fe:bc",
    "rssi": -52,
    "timestamp": 1764948000
  }
  ```

| 欄位名稱 | 型態 | 範例值 | 欄位說明 |
| :--- | :--- | :--- | :--- |
| `gate_id` | `String` | `GATE_01` | 感應閘門節點代號（可由 NVS / Web 動態設定） |
| `location` | `String` | `圖書館 1 樓大門` | 閘門部署之實體場域描述 |
| `item_name` | `String` | `RADAR_XAIOMI15` | 目標物品 BLE 廣播名稱，或近場刷卡之 `NFC_<UID>` |
| `ble_id` | `String` | `54:f8:7e:40:fe:bc` | 藍牙 MAC 位址或 NFC 標籤 UID（唯一識別鍵值） |
| `rssi` | `Integer` | `-52` | 經 1D 卡爾曼濾波後之訊號強度（dBm）；NFC 接觸感應固定為 `0` |
| `timestamp` | `Long` | `1764948000` | NTP 校時後之 Unix Timestamp（秒）；未校時前自動回退為開機毫秒數 |
