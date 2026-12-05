#include <Arduino.h>
#include <M5Unified.h>
#include <LittleFS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "RobotConfig.h"
#include "avatar/AudioLipsync.h"
#include "avatar/MaidAvatarRenderer.h"
#include "robot/GCodeRunner.h"
#include "robot/Kinematics.h"
#include "robot/ServoDriver.h"

// =========================================================
// 1. システム定数・ステート定義
// =========================================================
static constexpr uint32_t FRAME_INTERVAL_MS   = 30;   // ~33fps
static constexpr uint32_t CELEBRATE_HOLD_MS   = 4500; // Happy保持時間 (ms)
static constexpr uint32_t ERROR_HOLD_MS       = 2500; // Error表示時間 (ms)
static constexpr uint32_t EMERGENCY_HOLD_MS   = 2000; // BtnA 長押し緊急停止判定 (ms)
static constexpr uint32_t CALIB_HOLD_MS       = 1500; // BtnB 長押しキャリブレーション突入 (ms)

enum class SystemState : uint8_t {
  STATE_IDLE = 0,
  STATE_DRAWING,
  STATE_CELEBRATE,
  STATE_ERROR,
  STATE_CALIBRATION
};

static inline bool timeReached(uint32_t now, uint32_t target) {
  return (int32_t)(now - target) >= 0;
}

// =========================================================
// 2. グローバルインスタンス
// =========================================================
static MaidAvatarRenderer g_avatar;
static GCodeRunner        g_runner;
static IServoDriver*      g_servoDriver = nullptr;

static SystemState g_state             = SystemState::STATE_IDLE;
static uint32_t    g_stateUntilMs      = 0;
static bool        g_emergencyLatched  = false;

// キャリブレーション用状態
static uint8_t g_calibPreset  = 0;
static float   g_calibLeft    = 90.0f;
static float   g_calibRight   = 90.0f;
static bool    g_calibPenDown = false;
static char    g_calibLabel[32] = "90/90 (Mount Front +Y)";
static String  g_serialLine;

static void drawCalibrationScreen() {
  M5.Display.fillScreen(TFT_BLACK);
  M5.Display.setTextColor(TFT_CYAN, TFT_BLACK);
  M5.Display.setTextDatum(TC_DATUM);
  M5.Display.setTextSize(2);
  M5.Display.drawString("SERVO CALIBRATION", 160, 12);

  M5.Display.setTextColor(TFT_YELLOW, TFT_BLACK);
  M5.Display.drawString(g_calibLabel, 160, 48);

  char buf[64];
  M5.Display.setTextColor(TFT_WHITE, TFT_BLACK);
  snprintf(buf, sizeof(buf), "L (CH0): %5.1f deg", g_calibLeft);
  M5.Display.drawString(buf, 160, 88);
  snprintf(buf, sizeof(buf), "R (CH1): %5.1f deg", g_calibRight);
  M5.Display.drawString(buf, 160, 114);
  snprintf(buf, sizeof(buf), "Pen(CH2): %s", g_calibPenDown ? "DOWN (120)" : "UP (172)");
  M5.Display.drawString(buf, 160, 140);

  M5.Display.setTextSize(1);
  M5.Display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  snprintf(buf, sizeof(buf), "Inv(L/R): %d/%d  Off(L/R): %.1f/%.1f",
           RobotConfig::SERVO_INVERT_LEFT ? 1 : 0,
           RobotConfig::SERVO_INVERT_RIGHT ? 1 : 0,
           RobotConfig::SERVO_OFFSET_LEFT,
           RobotConfig::SERVO_OFFSET_RIGHT);
  M5.Display.drawString(buf, 160, 178);
  M5.Display.drawString("Mount arms straight forward (+Y) at 90/90", 160, 196);

  M5.Display.setTextColor(TFT_GREEN, TFT_BLACK);
  M5.Display.drawString("[A] Next Angle   [B] Pen UP/DN   [C] Exit", 160, 220);
}

static void applyCalibrationPreset(uint8_t preset) {
  g_calibPreset = preset % 4;
  if (g_calibPreset == 0) {
    g_calibLeft  = 90.0f;
    g_calibRight = 90.0f;
    snprintf(g_calibLabel, sizeof(g_calibLabel), "90/90 (Mount Front +Y)");
  } else if (g_calibPreset == 1) {
    g_calibLeft  = 120.0f;
    g_calibRight = 120.0f;
    snprintf(g_calibLabel, sizeof(g_calibLabel), "120/120 (CCW Check)");
  } else if (g_calibPreset == 2) {
    g_calibLeft  = 60.0f;
    g_calibRight = 60.0f;
    snprintf(g_calibLabel, sizeof(g_calibLabel), "60/60 (CW Check)");
  } else {
    ArmAngles homeAngles;
    if (Kinematics::solveIK(RobotConfig::HOME_X, RobotConfig::HOME_Y, homeAngles)) {
      g_calibLeft  = homeAngles.leftDeg;
      g_calibRight = homeAngles.rightDeg;
    }
    snprintf(g_calibLabel, sizeof(g_calibLabel), "HOME (0, 25)");
  }
  g_runner.setCalibrationAngles(g_calibLeft, g_calibRight);
  drawCalibrationScreen();
}

static void enterCalibrationMode() {
  g_state        = SystemState::STATE_CALIBRATION;
  g_calibPenDown = false;
  g_runner.setCalibrationPen(false);
  applyCalibrationPreset(0);
  Serial.println("[State] -> CALIBRATION (90/90 deg). BtnA=Angle, BtnB=Pen, BtnC=Exit");
}

static void exitCalibrationMode() {
  g_calibPenDown = false;
  g_runner.setCalibrationPen(false);
  g_runner.snapToHome();
  g_state = SystemState::STATE_IDLE;
  g_avatar.setExpression(Expression::Neutral);
  Serial.println("[State] CALIBRATION -> IDLE (Home)");
}

static void handleSerialCommands() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c != '\n') {
      if (g_serialLine.length() < 64) g_serialLine += c;
      continue;
    }

    g_serialLine.trim();
    if (g_serialLine.length() == 0) continue;

    if (g_serialLine.equalsIgnoreCase("cal")) {
      if (g_state == SystemState::STATE_IDLE || g_state == SystemState::STATE_CALIBRATION) {
        enterCalibrationMode();
      }
    } else if (g_serialLine.equalsIgnoreCase("home")) {
      if (g_state == SystemState::STATE_CALIBRATION) {
        exitCalibrationMode();
      } else if (g_state == SystemState::STATE_IDLE) {
        g_runner.snapToHome();
      }
    } else if (g_serialLine.startsWith("set ") || g_serialLine.startsWith("SET ")) {
      if (g_state == SystemState::STATE_IDLE || g_state == SystemState::STATE_CALIBRATION) {
        float lDeg = 90.0f, rDeg = 90.0f;
        if (sscanf(g_serialLine.c_str() + 4, "%f %f", &lDeg, &rDeg) == 2) {
          g_state      = SystemState::STATE_CALIBRATION;
          g_calibLeft  = lDeg;
          g_calibRight = rDeg;
          snprintf(g_calibLabel, sizeof(g_calibLabel), "Serial Custom");
          g_runner.setCalibrationAngles(g_calibLeft, g_calibRight);
          drawCalibrationScreen();
        }
      }
    } else if (g_serialLine.startsWith("pen ") || g_serialLine.startsWith("PEN ")) {
      if (g_state == SystemState::STATE_IDLE || g_state == SystemState::STATE_CALIBRATION) {
        int val = atoi(g_serialLine.c_str() + 4);
        g_calibPenDown = (val != 0);
        g_runner.setCalibrationPen(g_calibPenDown);
        if (g_state == SystemState::STATE_CALIBRATION) {
          drawCalibrationScreen();
        }
      }
    }
    g_serialLine = "";
  }
}

// =========================================================
// 3. Core 0: ロボット制御タスク (Gコード解釈・補間・IK・サーボ更新)
// =========================================================
static void robotControlTask(void* pvParameters) {
  (void)pvParameters;
  for (;;) {
    g_runner.processLoopStep();
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

// =========================================================
// 4. Arduino setup (Core 1)
// =========================================================
void setup() {
  auto cfg = M5.config();
  cfg.external_speaker.hat_spk = false;
  M5.begin(cfg);
  Serial.begin(115200);
  randomSeed(esp_random());

  Serial.println("\n=== M5Stack Core2 Maidroid x SCARA Drawing Robot ===");

  // LittleFS マウント
  if (!LittleFS.begin(false)) {
    Serial.println("[FS] LittleFS mount failed! Run 'Upload Filesystem Image'.");
  } else {
    Serial.println("[FS] LittleFS mounted successfully.");
  }

  // 音声＆リップシンク初期化 (Core 0 / Stack 8192)
  AudioLipsync::begin(190);

  // アバター描画バッファ初期化
  M5.Display.setRotation(1);
  g_avatar.begin(&M5.Display);
  g_avatar.setExpression(Expression::Neutral);

  // サーボドライバ＆GCodeRunner 初期化 (起動時ペンUP＆ホーム復帰)
  g_servoDriver = createActiveServoDriver();
  if (!g_servoDriver || !g_servoDriver->begin()) {
    Serial.println("[Robot] ServoDriver initialization warning (check wiring or Dummy mode).");
  }
  g_runner.begin(g_servoDriver);

  // ロボット制御タスク起動 (Core 0)
  xTaskCreatePinnedToCore(
    robotControlTask,
    "RobotControlTask",
    4096,
    nullptr,
    1,
    nullptr,
    PRO_CPU_NUM
  );

  M5.BtnB.setHoldThresh(CALIB_HOLD_MS);

  g_state = SystemState::STATE_IDLE;
  Serial.println("[System] Ready. Tap BtnA to draw (Hold BtnA 2s=Abort, Hold BtnB 1.5s=Calib).");
}

// =========================================================
// 5. Arduino loop (Core 1: 30fps UI・演出 & ステートマシン)
// =========================================================
void loop() {
  const uint32_t frameStart = millis();
  M5.update();
  handleSerialCommands();

  const bool startedInCalib = (g_state == SystemState::STATE_CALIBRATION);

  // --- ステートマシン更新 ---
  switch (g_state) {
    case SystemState::STATE_IDLE:
      // BtnB 長押し (1.5秒) でサーボキャリブレーションモードへ
      if (M5.BtnB.wasHold()) {
        enterCalibrationMode();
        break;
      }

      // BtnA タップで描画ジョブ開始
      if (M5.BtnA.wasClicked()) {
        g_runner.clearCompletedOrError();
        if (g_runner.enqueueHeartPattern()) {
          g_state            = SystemState::STATE_DRAWING;
          g_emergencyLatched = false;
          g_avatar.setExpression(Expression::Angry);
          Serial.println("[State] IDLE -> DRAWING (Angry)");
        } else {
          g_state        = SystemState::STATE_ERROR;
          g_stateUntilMs = frameStart + ERROR_HOLD_MS;
          g_avatar.setExpression(Expression::Angry);
          Serial.println("[State] IDLE -> ERROR (Failed to enqueue)");
        }
      }
      break;

    case SystemState::STATE_DRAWING:
      // 描画中の BtnA 長押し (2秒以上) で緊急停止＆ペンUP・ホーム復帰
      if (M5.BtnA.pressedFor(EMERGENCY_HOLD_MS)) {
        if (!g_emergencyLatched) {
          g_emergencyLatched = true;
          g_runner.requestAbort();
          g_state = SystemState::STATE_IDLE;
          g_avatar.setExpression(Expression::Neutral);
          Serial.println("[State] DRAWING -> IDLE (Emergency Abort by BtnA Hold)");
        }
        break;
      }

      // ロボットタスクの完了・エラー監視
      if (g_runner.getStatus() == RunnerStatus::Completed) {
        g_runner.clearCompletedOrError();
        g_state        = SystemState::STATE_CELEBRATE;
        g_stateUntilMs = frameStart + CELEBRATE_HOLD_MS;
        g_avatar.setExpression(Expression::Happy);
        AudioLipsync::playRandomMaidVoice();
        Serial.println("[State] DRAWING -> CELEBRATE (Happy + Voice)");
      } else if (g_runner.getStatus() == RunnerStatus::Error) {
        g_runner.clearCompletedOrError();
        g_state        = SystemState::STATE_ERROR;
        g_stateUntilMs = frameStart + ERROR_HOLD_MS;
        g_avatar.setExpression(Expression::Angry);
        Serial.println("[State] DRAWING -> ERROR (Kinematics/FS Error)");
      }
      break;

    case SystemState::STATE_CELEBRATE:
      // 音声再生終了かつ保持時間経過で IDLE へ自動復帰
      if (timeReached(frameStart, g_stateUntilMs) && !AudioLipsync::isSpeaking()) {
        g_state = SystemState::STATE_IDLE;
        g_avatar.setExpression(Expression::Neutral);
        Serial.println("[State] CELEBRATE -> IDLE (Neutral)");
      }
      break;

    case SystemState::STATE_ERROR:
      // 短時間 Angry 表示後に IDLE へ復帰
      if (timeReached(frameStart, g_stateUntilMs)) {
        g_state = SystemState::STATE_IDLE;
        g_avatar.setExpression(Expression::Neutral);
        Serial.println("[State] ERROR -> IDLE (Neutral)");
      }
      break;

    case SystemState::STATE_CALIBRATION:
      // BtnA: テスト角度プリセット切替 (90/90 -> 120/120 -> 60/60 -> HOME)
      if (M5.BtnA.wasClicked()) {
        applyCalibrationPreset(g_calibPreset + 1);
      }
      // BtnB: ペン UP / DOWN 切替
      if (M5.BtnB.wasClicked()) {
        g_calibPenDown = !g_calibPenDown;
        g_runner.setCalibrationPen(g_calibPenDown);
        drawCalibrationScreen();
      }
      // BtnC: キャリブレーション終了 (HOME 復帰)
      if (M5.BtnC.wasClicked()) {
        exitCalibrationMode();
      }
      break;
  }

  // キャリブレーション中以外はデバッグ補助＆アバター描画を実行
  if (g_state != SystemState::STATE_CALIBRATION) {
    if (!startedInCalib) {
      // デバッグ補助: BtnBで表情順送り，BtnCでボイス単発再生
      if (M5.BtnB.wasClicked()) {
        uint8_t nextExpr = ((uint8_t)g_avatar.expression + 1) % 6;
        g_avatar.setExpression((Expression)nextExpr);
      }
      if (M5.BtnC.wasClicked()) {
        AudioLipsync::playRandomMaidVoice();
      }
    }

    // --- アバター更新 & 描画 (~33fps 固定周期) ---
    g_avatar.update(frameStart, AudioLipsync::isSpeaking(), AudioLipsync::getLipSyncLevel());
    g_avatar.draw(&M5.Display);
  }

  const uint32_t elapsed = millis() - frameStart;
  if (elapsed < FRAME_INTERVAL_MS) {
    delay(FRAME_INTERVAL_MS - elapsed);
  }
}