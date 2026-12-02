#include "web_portal.h"
#include "storage_manager.h"
#include "drv_buzzer.h"
#include <WebServer.h>
#include <WiFi.h>
#include <time.h>

static WebServer s_server(80);
static SystemConfig* s_cfg = nullptr;
static void (*s_onRssiChanged)(int) = nullptr;

// 格式化當前 NTP 時間字串（UTC+8）
static String getFormattedTime() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 10)) {
    return "尚未校時";
  }
  char buf[32];
  strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &timeinfo);
  return String(buf);
}

// =========================================================================
// HTTP 路由處理函式
// =========================================================================

static void handleRoot() {
  if (s_cfg == nullptr) {
    s_server.send(500, "text/plain", "Config not initialized");
    return;
  }

  String html = R"rawliteral(<!DOCTYPE html>
<html lang="zh-Hant">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>失物雷達閘門維護頁</title>
<style>
  body { font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif; background: #0f172a; color: #e2e8f0; margin: 0; padding: 16px; }
  .card { max-width: 480px; margin: 0 auto 16px; background: #1e293b; border-radius: 12px; padding: 18px; box-shadow: 0 4px 12px rgba(0,0,0,0.3); }
  h2 { margin: 0 0 12px; font-size: 18px; color: #38bdf8; }
  .grid { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; font-size: 13px; }
  .stat { background: #0f172a; padding: 10px; border-radius: 8px; }
  .stat span { display: block; color: #94a3b8; font-size: 11px; margin-bottom: 4px; }
  label { display: block; margin-top: 12px; font-size: 13px; color: #cbd5e1; }
  input { width: 100%; box-sizing: border-box; margin-top: 4px; padding: 10px; border-radius: 8px; border: 1px solid #334155; background: #0f172a; color: #f8fafc; font-size: 14px; }
  .btn { width: 100%; margin-top: 16px; padding: 11px; border: none; border-radius: 8px; font-size: 14px; font-weight: 600; cursor: pointer; }
  .btn-primary { background: #0284c7; color: #fff; }
  .btn-row { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; margin-top: 10px; }
  .btn-sub { background: #334155; color: #e2e8f0; margin-top: 0; }
  .btn-danger { background: #b91c1c; color: #fff; margin-top: 0; }
</style>
</head>
<body>
  <div class="card">
    <h2>硬體即時健康度</h2>
    <div class="grid">
      <div class="stat"><span>閘門 IP</span>)rawliteral";

  html += WiFi.localIP().toString();
  html += R"rawliteral(</div><div class="stat"><span>剩餘記憶體</span>)rawliteral";
  html += String(ESP.getFreeHeap() / 1024) + " KB";
  html += R"rawliteral(</div><div class="stat"><span>Wi-Fi 訊號</span>)rawliteral";
  html += String(WiFi.RSSI()) + " dBm";
  html += R"rawliteral(</div><div class="stat"><span>離線待補傳</span>)rawliteral";
  html += String(storageGetOfflineCount()) + " 筆";
  html += R"rawliteral(</div><div class="stat" style="grid-column: span 2;"><span>NTP 系統時間 (UTC+8)</span>)rawliteral";
  html += getFormattedTime();
  html += R"rawliteral(</div></div></div>
  <div class="card">
    <h2>閘門動態參數設定（NVS 持久化）</h2>
    <form action="/save" method="POST">
      <label>閘門代號 (GATE_ID)</label>
      <input type="text" name="gate_id" value=")rawliteral";
  html += s_cfg->gateId;
  html += R"rawliteral(" required>
      <label>感應地點描述 (LOCATION)</label>
      <input type="text" name="location" value=")rawliteral";
  html += s_cfg->locationDesc;
  html += R"rawliteral(" required>
      <label>RSSI 訊號門檻 (dBm，桌面 -55 / 走廊 -65)</label>
      <input type="number" name="rssi_th" min="-95" max="-20" value=")rawliteral";
  html += String(s_cfg->rssiThreshold);
  html += R"rawliteral(" required>
      <label>掛失物品清單（逗號分隔）</label>
      <input type="text" name="lost_csv" value=")rawliteral";
  html += s_cfg->lostItemsCsv;
  html += R"rawliteral(">
      <button type="submit" class="btn btn-primary">儲存並立即套用</button>
    </form>
    <div class="btn-row">
      <form action="/beep?type=short1" method="POST"><button type="submit" class="btn btn-sub">試聽：一般過閘</button></form>
      <form action="/beep?type=error" method="POST"><button type="submit" class="btn btn-sub">試聽：異常長音</button></form>
      <form action="/beep?type=alert" method="POST"><button type="submit" class="btn btn-danger">試聽：掛失警報</button></form>
      <form action="/beep?type=ack" method="POST"><button type="submit" class="btn btn-sub">一鍵消音確認</button></form>
    </div>
    <form action="/reboot" method="POST"><button type="submit" class="btn btn-danger">重啟設備</button></form>
  </div>
</body>
</html>)rawliteral";

  s_server.send(200, "text/html; charset=utf-8", html);
}

static void handleSave() {
  if (s_cfg == nullptr) return;

  if (s_server.hasArg("gate_id"))  s_cfg->gateId        = s_server.arg("gate_id");
  if (s_server.hasArg("location")) s_cfg->locationDesc  = s_server.arg("location");
  if (s_server.hasArg("rssi_th"))  s_cfg->rssiThreshold = s_server.arg("rssi_th").toInt();
  if (s_server.hasArg("lost_csv")) s_cfg->lostItemsCsv  = s_server.arg("lost_csv");

  s_cfg->gateId.trim();
  s_cfg->locationDesc.trim();
  s_cfg->lostItemsCsv.trim();

  // 1. 寫入 NVS 永久保存
  storageSaveConfig(*s_cfg);

  // 2. 立即通知 Core 0 更新 RSSI 門檻（免重開機）
  if (s_onRssiChanged != nullptr) {
    s_onRssiChanged(s_cfg->rssiThreshold);
  }

  playBuzzer(SOUND_SHORT_2);
  s_server.sendHeader("Location", "/");
  s_server.send(303);
}

static void handleBeep() {
  String t = s_server.arg("type");
  if (t == "short1")     playBuzzer(SOUND_SHORT_1);
  else if (t == "error") playBuzzer(SOUND_LONG_ERROR);
  else if (t == "alert") playBuzzer(SOUND_ALERT);
  else                   playBuzzer(SOUND_SHORT_2);

  s_server.sendHeader("Location", "/");
  s_server.send(303);
}

static void handleReboot() {
  s_server.send(200, "text/plain; charset=utf-8", "設備將於 1 秒後重啟...");
  delay(300);
  ESP.restart();
}

// =========================================================================
// 對外公開函式實作
// =========================================================================

void webPortalInit(SystemConfig* cfg, void (*onRssiChanged)(int)) {
  s_cfg = cfg;
  s_onRssiChanged = onRssiChanged;

  s_server.on("/", HTTP_GET, handleRoot);
  s_server.on("/save", HTTP_POST, handleSave);
  s_server.on("/beep", HTTP_POST, handleBeep);
  s_server.on("/reboot", HTTP_POST, handleReboot);
  s_server.begin();

  Serial.printf("[Web 維護頁] 已啟動 -> 請於瀏覽器開啟 http://%s\n",
                WiFi.localIP().toString().c_str());
}

void webPortalHandleClient() {
  s_server.handleClient();
}
