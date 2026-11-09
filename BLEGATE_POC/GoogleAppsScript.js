/**
 * 失物雷達（Lost Property Radar）- 雲端接收端點腳本
 * 
 * 部署指引：
 * 1. 於 Google 試算表選單點選「擴充功能」->「Apps Script」。
 * 2. 貼上本檔案程式碼並儲存。
 * 3. 點選右上角「部署」->「新增部署作業」。
 * 4. 類型選取「網頁應用程式（Web App）」。
 *    - 執行身分：我
 *    - 誰可以存取：所有人（Anyone）
 * 5. 複製生成的 `/exec` 結尾網址，貼入 ESP32 韌體中的 SERVER_URL。
 */

function doPost(e) {
  var sheet = SpreadsheetApp.getActiveSpreadsheet().getActiveSheet();
  var data = JSON.parse(e.postData.contents);
  
  // 取得台灣標準時間（UTC+8）
  var now = Utilities.formatDate(new Date(), "Asia/Taipei", "yyyy/MM/dd HH:mm:ss");
  
  // 依 A 欄到 F 欄順序追加寫入試算表
  sheet.appendRow([
    data.gate_id,    // A 欄：閘門代號
    data.location,   // B 欄：感應地點
    data.item_name,  // C 欄：物品名稱
    data.ble_id,     // D 欄：MAC 位址
    data.rssi,       // E 欄：訊號強度 (dBm)
    now              // F 欄：過閘時間
  ]);
  
  return ContentService.createTextOutput("SUCCESS");
}

// 測試用函式：可在 Apps Script 編輯器內部直接執行驗證試算表寫入
function test() {
  var dummyEvent = {
    postData: {
      contents: JSON.stringify({
        gate_id: "GATE_01",
        location: "圖書館 1 樓大門",
        item_name: "RADAR_TEST",
        ble_id: "AA:BB:CC:DD:EE:FF",
        rssi: -50,
        timestamp: 123456
      })
    }
  };
  doPost(dummyEvent);
}
