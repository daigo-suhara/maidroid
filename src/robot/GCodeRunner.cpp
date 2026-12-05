#include "robot/GCodeRunner.h"
#include "RobotConfig.h"
#include <LittleFS.h>
#include <freertos/task.h>
#include <ctype.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

using namespace RobotConfig;

bool GCodeRunner::begin(IServoDriver* driver) {
  _driver = driver;
  if (!_driver) return false;

  _cmdQueue = xQueueCreate(GCODE_QUEUE_SIZE, GCODE_LINE_MAX);
  if (!_cmdQueue) {
    Serial.println("[GCode] Failed to create command queue!");
    return false;
  }

  _speedMmS       = DEFAULT_SPEED_MMS;
  _status         = RunnerStatus::Idle;
  _abortRequested = false;

  // 起動時にペンUP＆ホーム角度を確実にサーボへ送信
  setPenWithWait(false);
  snapToHome();
  return true;
}

bool GCodeRunner::enqueueLine(const char* line) {
  if (!_cmdQueue || !line) return false;

  char buf[GCODE_LINE_MAX];
  strncpy(buf, line, GCODE_LINE_MAX - 1);
  buf[GCODE_LINE_MAX - 1] = '\0';

  if (xQueueSend(_cmdQueue, buf, pdMS_TO_TICKS(50)) != pdTRUE) {
    Serial.println("[GCode] Queue full! Command dropped.");
    return false;
  }
  return true;
}

bool GCodeRunner::enqueueHeartPattern() {
  if (!_cmdQueue) return false;

  // ハート曲線 (媒介変数表示) を作業領域中央 (0, 75) 付近へスケーリング
  // x(t) = 16 sin^3(t)                          -> 範囲 [-16, +16]
  // y(t) = 13 cos(t) - 5 cos(2t) - 2 cos(3t) - cos(4t) -> 範囲 [-17, +12]
  constexpr int   STEPS   = 48;
  constexpr float SCALE   = 1.55f; // 幅 約50mm, 高さ 約45mm (安全境界内)
  constexpr float CENTERX = 0.0f;
  constexpr float CENTERY = 78.0f;

  char cmd[GCODE_LINE_MAX];
  enqueueLine("M5"); // ペンUP

  for (int i = 0; i <= STEPS; ++i) {
    float t  = (2.0f * (float)M_PI * (float)i) / (float)STEPS;
    float st = sinf(t);
    float hx = 16.0f * st * st * st;
    float hy = 13.0f * cosf(t) - 5.0f * cosf(2.0f * t) - 2.0f * cosf(3.0f * t) - cosf(4.0f * t);

    float px = CENTERX + hx * SCALE;
    float py = CENTERY + hy * SCALE;

    if (i == 0) {
      snprintf(cmd, sizeof(cmd), "G0 X%.2f Y%.2f", px, py);
      if (!enqueueLine(cmd)) return false;
      if (!enqueueLine("M3")) return false; // 開始点でペンDOWN
    } else {
      snprintf(cmd, sizeof(cmd), "G1 X%.2f Y%.2f F%.0f", px, py, DEFAULT_SPEED_MMS);
      if (!enqueueLine(cmd)) return false;
    }
  }

  enqueueLine("M5");  // ペンUP
  enqueueLine("G28"); // ホーム復帰
  Serial.println("[GCode] Enqueued procedural heart pattern.");
  return true;
}

bool GCodeRunner::runFile(const char* path) {
  if (!path) return false;
  File f = LittleFS.open(path, "r");
  if (!f) {
    Serial.printf("[GCode Error] Failed to open file: %s\n", path);
    _status = RunnerStatus::Error;
    return false;
  }

  size_t count = 0;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    // コメント (;) 除去とトリム
    int commentIdx = line.indexOf(';');
    if (commentIdx >= 0) {
      line = line.substring(0, commentIdx);
    }
    line.trim();
    if (line.length() == 0) continue;

    if (!enqueueLine(line.c_str())) {
      f.close();
      _status = RunnerStatus::Error;
      return false;
    }
    ++count;
  }

  f.close();
  Serial.printf("[GCode] Loaded %u lines from %s\n", (unsigned)count, path);
  return (count > 0);
}

void GCodeRunner::requestAbort() {
  _abortRequested = true;
}

void GCodeRunner::clearCompletedOrError() {
  if (_status == RunnerStatus::Completed || _status == RunnerStatus::Error) {
    _status = RunnerStatus::Idle;
  }
}

void GCodeRunner::processLoopStep() {
  if (!_cmdQueue) return;

  // 緊急停止リクエスト処理
  if (_abortRequested) {
    Serial.println("[GCode] Emergency Abort! Lifting pen and homing...");
    xQueueReset(_cmdQueue);
    setPenWithWait(false);
    moveHome();
    _abortRequested = false;
    _status         = RunnerStatus::Idle;
    return;
  }

  char line[GCODE_LINE_MAX];
  if (xQueueReceive(_cmdQueue, line, pdMS_TO_TICKS(10)) == pdTRUE) {
    _status = RunnerStatus::Running;

    bool ok = executeLine(line);
    if (_abortRequested) {
      // 実行中に中断された場合は次ループ先頭で安全復帰させる
      return;
    }

    if (!ok) {
      // 到達不能座標等のエラー発生時: 即時ペンUP・キュー破棄・Error状態へ
      Serial.printf("[GCode Error] Execution failed on line: %s\n", line);
      xQueueReset(_cmdQueue);
      setPenWithWait(false);
      _status = RunnerStatus::Error;
      return;
    }

    // キューが空になったら1ジョブ完了とみなす
    if (uxQueueMessagesWaiting(_cmdQueue) == 0) {
      setPenWithWait(false);
      _status = RunnerStatus::Completed;
      Serial.println("[GCode] Job completed.");
    }
  }
}

bool GCodeRunner::parseFloatParam(const char* line, char key, float& outVal) {
  const char* p = strchr(line, key);
  if (!p) p = strchr(line, tolower(key));
  if (!p) return false;

  char* endPtr = nullptr;
  float val = strtof(p + 1, &endPtr);
  if (endPtr == (p + 1) || isnan(val) || isinf(val)) {
    return false;
  }
  outVal = val;
  return true;
}

bool GCodeRunner::executeLine(const char* line) {
  if (!line || line[0] == '\0') return true;

  // 速度指定 (F: mm/s 扱い．値が大きすぎる場合は mm/min 換算も考慮せず上限クランプ)
  float fVal = 0.0f;
  if (parseFloatParam(line, 'F', fVal)) {
    if (fVal < MIN_SPEED_MMS) fVal = MIN_SPEED_MMS;
    if (fVal > MAX_SPEED_MMS) fVal = MAX_SPEED_MMS;
    _speedMmS = fVal;
  }

  // G28: ホーム復帰
  if (strstr(line, "G28") != nullptr) {
    setPenWithWait(false);
    return moveHome();
  }

  // M3: ペンDOWN / M5: ペンUP
  if (strstr(line, "M3") != nullptr || strstr(line, "M03") != nullptr) {
    setPenWithWait(true);
    return true;
  }
  if (strstr(line, "M5") != nullptr || strstr(line, "M05") != nullptr) {
    setPenWithWait(false);
    return true;
  }

  // G0 / G1: 移動および Z軸ペン制御
  if (strstr(line, "G0") != nullptr || strstr(line, "G1") != nullptr) {
    float zVal = 0.0f;
    if (parseFloatParam(line, 'Z', zVal)) {
      // Z <= 0 をペンDOWN，Z > 0 をペンUP として解釈
      setPenWithWait(zVal <= 0.0f);
    }

    float targetX = _currentPos.x;
    float targetY = _currentPos.y;
    bool hasX = parseFloatParam(line, 'X', targetX);
    bool hasY = parseFloatParam(line, 'Y', targetY);

    if (hasX || hasY) {
      return moveLinear(targetX, targetY);
    }
    return true;
  }

  // 未対応コマンドは無視して継続
  return true;
}

bool GCodeRunner::moveLinear(float targetX, float targetY) {
  if (!_driver) return false;

  // 目標座標の事前安全チェック
  if (!Kinematics::isWithinWorkspace(targetX, targetY)) {
    Serial.printf("[GCode Error] Target (%.2f, %.2f) out of workspace!\n", targetX, targetY);
    return false;
  }

  const float dx   = targetX - _currentPos.x;
  const float dy   = targetY - _currentPos.y;
  const float dist = sqrtf(dx * dx + dy * dy);

  if (dist < POS_TOLERANCE_MM) {
    return true;
  }

  int steps = (int)ceilf(dist / INTERP_STEP_MM);
  if (steps < 1) steps = 1;

  const float stepDist = dist / (float)steps;
  uint32_t stepDelayMs = (uint32_t)roundf((stepDist / _speedMmS) * 1000.0f);
  if (stepDelayMs < 2) stepDelayMs = 2; // FreeRTOS Watchdog 回避の最小遅延

  const float startX = _currentPos.x;
  const float startY = _currentPos.y;

  for (int i = 1; i <= steps; ++i) {
    if (_abortRequested) {
      return true;
    }

    float t  = (float)i / (float)steps;
    float nx = startX + dx * t;
    float ny = startY + dy * t;

    ArmAngles angles;
    if (!Kinematics::solveIK(nx, ny, angles)) {
      return false;
    }

    _driver->setAngle(SERVO_CH_LEFT,  angles.leftDeg);
    _driver->setAngle(SERVO_CH_RIGHT, angles.rightDeg);
    _currentPos = {nx, ny};

    vTaskDelay(pdMS_TO_TICKS(stepDelayMs));
  }

  return true;
}

bool GCodeRunner::moveHome() {
  const float dx = HOME_X - _currentPos.x;
  const float dy = HOME_Y - _currentPos.y;
  if (sqrtf(dx * dx + dy * dy) < POS_TOLERANCE_MM) {
    return snapToHome();
  }
  return moveLinear(HOME_X, HOME_Y);
}

bool GCodeRunner::snapToHome() {
  if (!_driver) return false;
  ArmAngles angles;
  if (!Kinematics::solveIK(HOME_X, HOME_Y, angles)) {
    return false;
  }
  _driver->setAngle(SERVO_CH_LEFT,  angles.leftDeg);
  _driver->setAngle(SERVO_CH_RIGHT, angles.rightDeg);
  _currentPos = {HOME_X, HOME_Y};
  Serial.printf("[GCode] Home (%.1f, %.1f) -> L=%.1f deg, R=%.1f deg\n",
                HOME_X, HOME_Y, angles.leftDeg, angles.rightDeg);
  return true;
}

void GCodeRunner::setCalibrationAngles(float leftDeg, float rightDeg) {
  if (!_driver) return;
  _driver->setAngle(SERVO_CH_LEFT,  leftDeg);
  _driver->setAngle(SERVO_CH_RIGHT, rightDeg);
  Serial.printf("[Calib] L=%.1f deg, R=%.1f deg\n", leftDeg, rightDeg);
}

void GCodeRunner::setCalibrationPen(bool down) {
  if (!_driver) return;
  _driver->setPen(down);
  Serial.printf("[Calib] Pen -> %s\n", down ? "DOWN" : "UP");
}

void GCodeRunner::setPenWithWait(bool down) {
  if (!_driver) return;
  if (_driver->isPenDown() == down) return;
  _driver->setPen(down);
  vTaskDelay(pdMS_TO_TICKS(LIFT_WAIT_MS));
}