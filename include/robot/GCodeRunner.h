#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "robot/ServoDriver.h"
#include "robot/Kinematics.h"

enum class RunnerStatus : uint8_t {
  Idle = 0,
  Running,
  Completed,
  Error
};

class GCodeRunner {
public:
  static constexpr size_t GCODE_LINE_MAX   = 64;
  static constexpr size_t GCODE_QUEUE_SIZE = 128;

  bool begin(IServoDriver* driver);

  // スレッドセーフな1行投入 (タッチ手書きや外部通信からも利用可能)
  bool enqueueLine(const char* line);

  // 供給源1: 内蔵プロシージャル「ハートマーク」Gコード投入
  bool enqueueHeartPattern();

  // 供給源2: LittleFS 上の .gcode ファイルをストリーム読み込みして投入
  bool runFile(const char* path);

  // 緊急停止・キュー破棄・ペンUP・ホーム復帰要求 (UIタスクから即時呼び出し可能)
  void requestAbort();

  // Core 0 の RobotControlTask から周期呼び出しするメイン処理
  void processLoopStep();

  // 状態取得・クリア
  RunnerStatus getStatus() const { return _status; }
  void clearCompletedOrError();
  Point2D getCurrentPosition() const { return _currentPos; }

  // キャリブレーション用 (Idle時のみ呼び出し)
  bool snapToHome();
  void setCalibrationAngles(float leftDeg, float rightDeg);
  void setCalibrationPen(bool down);

private:
  IServoDriver*         _driver         = nullptr;
  QueueHandle_t         _cmdQueue       = nullptr;
  volatile RunnerStatus _status         = RunnerStatus::Idle;
  volatile bool         _abortRequested = false;

  Point2D _currentPos = {0.0f, 25.0f};
  float   _speedMmS   = 100.0f;

  bool executeLine(const char* line);
  bool moveLinear(float targetX, float targetY);
  bool moveHome();
  void setPenWithWait(bool down);
  static bool parseFloatParam(const char* line, char key, float& outVal);
};