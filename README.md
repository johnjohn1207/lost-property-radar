# 失物雷達（Lost Property Radar）- 定點感應閘門韌體原型 (PoC)

本專案為場域型遺失物動向追蹤與協尋系統之硬體感應端原型（Proof of Concept）。透過低成本 **ESP32-WROOM-32D** 單晶片微控制器，部署於校園出入口、圖書館或特定走廊節點作為「定點感應閘門」，自動偵測攜帶 BLE（低功耗藍牙）廣播標籤之目標物品，並將即時過閘數據封裝為 JSON，透過 Wi-Fi HTTPS 安全通道上報至雲端資料庫。

---

## 專案核心特點

1. **極低硬體建造成本**：捨棄動輒數萬元的工業級 UHF RFID 閘門，改採開源 ESP32 晶片搭配 BLE 廣播接收，單一節點成本大幅壓低。
2. **多層邊緣運算過濾（Edge Filtering）**：
   * **前綴匹配**：僅針對名稱前綴為 `RADAR_` 之目標物品進行捕捉，完全剔除周遭智慧手環、耳機等雜訊裝置。
   * **訊號強度門檻（RSSI Filtering）**：預設 `-65 dBm`，確保物品真正「靠近閘門」才觸發，杜絕遠距離誤判。
   * **時間防抖冷卻（Debounce Cooldown）**：同一設備感應後強制冷卻 5 秒，避免重複洗板資料庫。
3. **射頻天線避讓共存技術（RF Coexistence）**：
   * 針對 ESP32 單一 2.4 GHz 實體天線架構，動態調配掃描占空比為 50%（Interval 160 / Window 80）。
   * 觸發上傳瞬間主動暫停 BLE 掃描，徹底根除 Wi-Fi 與藍牙封包碰撞斷線問題。
4. **雲端無額度限制整合**：
   * 採用 Google Apps Script Web App 作為接收端點，直連 Google 試算表（每日高達 20,000 次 API 額度），免除第三方測試平台之頻率限制（HTTP 429）。

---

## 專案目錄結構

```text
失物雷達/
├── BLEGATE_POC/
│   ├── BLEGATE_POC.ino       # ESP32 完整韌體原始碼（已脫敏，支援多熱點與 Google 302 轉址）
│   └── GoogleAppsScript.js   # 雲端試算表自動寫入腳本（含台灣 UTC+8 時區處理與手動測試函式）
├── dashboard.html            # 本地端可視化監控中心儀表板（離線原型展示）
├── .gitignore                # Git 忽略設定（防止敏感組態與暫存檔誤推）
└── README.md                 # 專案完整工程規格與部署說明文件
```

---

## 硬體規格與接線

* **微控制器**：ESP32-WROOM-32D（雙核心 Tensilica LX6 @ 240MHz，4MB Flash，CP2102 序列晶片）
* **板載指示燈（Status LED）**：`GPIO 2`（感應觸發並成功上報雲端時快速閃爍 2 次）
* **供電需求**：Micro-USB 5V / 1A 穩定供電

---

## 快速開始指南

### 第一步：雲端接收端建置（Google 試算表）

1. 新增一份 Google 試算表，命名為「**失物雷達過閘記錄**」。
2. 設定第一列標題欄位：
   * `A1: 閘門代號`、`B1: 感應地點`、`C1: 物品名稱`、`D1: MAC 位址`、`E1: 訊號強度 (dBm)`、`F1: 過閘時間`
3. 點選頂端選單 **`擴充功能` -> `Apps Script`**。
4. 清空內容，貼入 `BLEGATE_POC/GoogleAppsScript.js` 的完整程式碼並存檔。
5. 點選右上角 **`部署` -> `新增部署作業`**：
   * **類型**：選取「**網頁應用程式**」。
   * **執行身分**：選取「**我**」。
   * **誰可以存取**：務必選取「**所有人（Anyone）**」。
6. 點擊部署後，複製結尾為 **`/exec`** 的網頁應用程式網址。

### 第二步：ESP32 韌體設定與燒錄

1. 使用 **Arduino IDE** 開啟 `BLEGATE_POC/BLEGATE_POC.ino`。
2. 修改程式碼前段的組態參數：
   ```cpp
   // 替換為你的 Google Apps Script /exec 網址
   const char* SERVER_URL = "https://script.google.com/macros/s/.../exec";

   // 填入現場 Wi-Fi 或個人行動熱點資訊
   wifiMulti.addAP("YOUR_PRIMARY_WIFI_SSID", "YOUR_PRIMARY_WIFI_PASSWORD");
   wifiMulti.addAP("YOUR_BACKUP_WIFI_SSID", "YOUR_BACKUP_WIFI_PASSWORD");
   ```
3. **Arduino IDE 關鍵編譯設定（重要）**：
   * **開發板**：`ESP32 Dev Module`
   * **Partition Scheme**：務必選取 **`Huge APP (3MB No OTA/1MB SPIFFS)`**（Wi-Fi + BLE 同時載入編譯體積達 1.7 MB，預設分割表會編譯失敗）。
   * **Upload Speed**：建議設定為 **`115200`** 或 **`460800`**。
4. 點選「上傳」進行韌體燒錄。

---

## 測試驗證方式（模擬待尋物品）

1. 在 Android 或 iOS 手機下載 **`nRF Connect for Mobile`** 應用程式。
2. 進入 **`Advertiser`（廣播器）** 分頁，新增一組廣播設定：
   * **Name（名稱）**：設定為 `RADAR_` 開頭（例如 `RADAR_PHONE` 或 `RADAR_KEYS`）。
   * **Advertising Power（發射功率）**：設定為 High。
3. 開啟廣播，並持手機靠近 ESP32 閘門（距離 1 公尺內，訊號約大於 -65 dBm）。
4. **預期結果**：
   * ESP32 序列埠印出 `[過閘觸發]` 資訊。
   * 板載藍色 LED 閃爍 2 次。
   * Google 試算表在 1 至 2 秒內自動新增一筆精確過閘紀錄。

---

## 資料通訊規格書（API Specification）

提供軟體組與資料庫串接之標準 JSON Payload 規範：

* **傳輸協定**：HTTP POST
* **Content-Type**：`application/json`
* **資料結構範例**：
  ```json
  {
    "gate_id": "GATE_01",
    "location": "圖書館 1 樓大門",
    "item_name": "RADAR_XAIOMI15",
    "ble_id": "54:f8:7e:40:fe:bc",
    "rssi": -64,
    "timestamp": 11552
  }
  ```

| 欄位名稱 | 型態 | 範例值 | 欄位說明 |
| :--- | :--- | :--- | :--- |
| `gate_id` | `String` | `GATE_01` | 感應閘門節點代號 |
| `location` | `String` | `圖書館 1 樓大門` | 閘門部署之實體場域描述 |
| `item_name` | `String` | `RADAR_XAIOMI15` | 目標物品廣播識別名稱 |
| `ble_id` | `String` | `54:f8:7e:40:fe:bc` | 待尋標籤之藍牙 MAC 位址（唯一識別鍵值） |
| `rssi` | `Integer` | `-64` | 感應當下接收訊號強度（dBm） |
| `timestamp`| `Long` | `11552` | ESP32 微控制器開機累計毫秒數 |

---

## 團隊成員分工

* **硬體研發（閘門節點與韌體實作）**：使用者、@陳衍融（rsa）
* **軟體研發（後端資料庫與使用者介面）**：@Clare
