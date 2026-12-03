#include <Arduino.h>
#include <M5Unified.h>
#include <LittleFS.h>

#include "RobotConfig.h"
#include "ServoDriver.h"
#include "GCodeRunner.h"
#include "MaidAvatar.h"
#include "Audiolipsync.h"

// =========================================================
// 1. システム定数・ステート定義
// =========================================================
static constexpr uint32_t FRAME_INTERVAL_MS   = 30;   // ~33fps
static constexpr uint32_t CELEBRATE_HOLD_MS   = 4500; // Happy保持時間 (ms)
static constexpr uint32_t ERROR_HOLD_MS       = 2500; // Error表示時間 (ms)
static constexpr uint32_t EMERGENCY_HOLD_MS   = 2000; // BtnA 長押し緊急停止判定 (ms)

enum class SystemState : uint8_t {
  STATE_IDLE = 0,
  STATE_DRAWING,
  STATE_CELEBRATE,
  STATE_ERROR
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

  g_state = SystemState::STATE_IDLE;
  Serial.println("[System] Ready. Tap screen to interact, BtnA to draw (hold 2s to abort).");
}

// =========================================================
// 5. Arduino loop (Core 1: 30fps UI・演出 & ステートマシン)
// =========================================================
void loop() {
  const uint32_t frameStart = millis();
  M5.update();
  const auto touch = M5.Touch.getDetail();

  // --- ステートマシン更新 ---
  switch (g_state) {
    case SystemState::STATE_IDLE:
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
      } else if (touch.wasClicked()) {
        g_state        = SystemState::STATE_CELEBRATE;
        g_stateUntilMs = frameStart + CELEBRATE_HOLD_MS;
        g_avatar.setExpression(Expression::Happy);
        AudioLipsync::playRandomMaidVoice();
        Serial.println("[Touch] Interaction (Happy + Voice)");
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
  }

  // デバッグ補助: BtnBで表情順送り，BtnCでボイス単発再生
  if (M5.BtnB.wasClicked() && g_state == SystemState::STATE_IDLE) {
    uint8_t nextExpr = ((uint8_t)g_avatar.expression + 1) % 6;
    g_avatar.setExpression((Expression)nextExpr);
  }
  if (M5.BtnC.wasClicked()) {
    AudioLipsync::playRandomMaidVoice();
  }

  // --- アバター更新 & 描画 (~33fps 固定周期) ---
  g_avatar.update(frameStart, AudioLipsync::isSpeaking(), AudioLipsync::getLipSyncLevel());
  g_avatar.draw(&M5.Display);

  const uint32_t elapsed = millis() - frameStart;
  if (elapsed < FRAME_INTERVAL_MS) {
    delay(FRAME_INTERVAL_MS - elapsed);
  }
}