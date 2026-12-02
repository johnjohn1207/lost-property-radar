#ifndef FILTER_RSSI_H
#define FILTER_RSSI_H

#include <Arduino.h>

// =========================================================================
// 純數學 1D 卡爾曼濾波器（Header-Only 精簡版，無任何硬體依賴）
// =========================================================================
// 用途：平滑 2.4 GHz BLE 訊號在走廊中因人體遮擋與金屬反射產生的瞬時毛刺。

class RssiKalmanFilter {
public:
  RssiKalmanFilter(float processNoise = 0.065f, float measurementNoise = 2.5f)
    : _q(processNoise), _r(measurementNoise), _x(0.0f), _p(1.0f),
      _initialized(false), _lastUpdateMs(0) {}

  void reset() {
    _x = 0.0f;
    _p = 1.0f;
    _initialized = false;
    _lastUpdateMs = 0;
  }

  // 輸入一筆原始 RSSI，回傳平滑後的估計 RSSI
  float update(float measurement) {
    _lastUpdateMs = millis();

    if (!_initialized) {
      _x = measurement;
      _p = 1.0f;
      _initialized = true;
      return _x;
    }

    float pPred = _p + _q;          // 預測誤差協方差
    float k = pPred / (pPred + _r); // 計算卡爾曼增益 K
    _x = _x + k * (measurement - _x);
    _p = (1.0f - k) * pPred;
    return _x;
  }

  unsigned long getLastUpdateMs() const { return _lastUpdateMs; }

private:
  float _q;
  float _r;
  float _x;
  float _p;
  bool _initialized;
  unsigned long _lastUpdateMs;
};

#endif
