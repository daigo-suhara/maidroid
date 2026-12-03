#include <Arduino.h>
#include <M5Unified.h>
#include <LittleFS.h>
#include <math.h>

// =========================================================
// 1. ハードウェア・システム設定定数
// =========================================================
// Port.A (GPIO32): 圧力センサ入力（アナログ閾値判定）
// ※テスト時は本体タッチボタン BtnA 押下中も「圧力ON」として扱う
static constexpr int      PIN_PRESSURE_SENSOR     = 32;
static constexpr int      PRESSURE_ANALOG_THRESH  = 1800; // 0〜4095 (センサ特性に合わせ調整可)
static constexpr int      PRESSURE_HYSTERESIS     = 150;  // チャタリング防止用ヒステリシス幅
static constexpr bool     PRESSURE_ACTIVE_HIGH    = true; // 押下時に値が増える場合 true

// Happy復帰時間 (ms)
static constexpr uint32_t HAPPY_HOLD_MS           = 4500;

// 描画フレーム間隔 (ms) (~33fps)
static constexpr uint32_t FRAME_INTERVAL_MS       = 30;

// 音声チャンク設定 (16kHz / 16bit / Mono PCM 想定)
static constexpr uint32_t WAV_SAMPLE_RATE_DEFAULT = 16000;
static constexpr size_t   AUDIO_CHUNK_SAMPLES     = 512; // 32ms相当 @16kHz
static constexpr size_t   AUDIO_BUF_COUNT         = 3;   // トリプルバッファで途切れ防止

// =========================================================
// 2. カラーパレット (HTML版 PALETTE 準拠 RGB888)
// =========================================================
namespace Palette {
  static constexpr uint32_t BgSkin       = 0xFAD8C0; // 肌色背景
  static constexpr uint32_t Eye          = 0x2B2B2B; // 瞳・眉・口・まつげライン
  // 頬染め: bgSkin(#FAD8C0) に rgba(255, 105, 150, 0.45) をアルファ合成した実効色
  static constexpr uint32_t CheekBlended = 0xFCA6AA;
  static constexpr uint32_t LaceWhite    = 0xFFFFFF; // カチューシャ白・ハイライト
  static constexpr uint32_t LaceShadow   = 0xE0D6D0; // フリル陰影
  static constexpr uint32_t Ribbon       = 0xFF5522; // メイドリボン
  static constexpr uint32_t MouthInner   = 0xD86C70; // 開口時の口内色
}

// オーバーフロー安全な時間経過判定 (now >= target)
static inline bool timeReached(uint32_t now, uint32_t target) {
  return (int32_t)(now - target) >= 0;
}

// =========================================================
// 3. 表情・状態定義
// =========================================================
enum class Expression : uint8_t {
  Neutral = 0,
  Happy,
  Angry,
  Sad,
  Doubt,
  Sleepy
};

enum class BlinkState : uint8_t {
  Idle = 0,
  Closing,
  Opening
};

enum class EyelashMode : uint8_t {
  Open = 0,
  Happy,
  Closed
};

// =========================================================
// 4. 非同期WAV再生 & リアルタイム振幅リップシンク管理
// =========================================================
static QueueHandle_t  g_audioQueue   = nullptr;
static volatile float g_lipSyncLevel = 0.0f;
static volatile bool  g_isSpeaking   = false;
static int16_t        g_pcmBuffers[AUDIO_BUF_COUNT][AUDIO_CHUNK_SAMPLES];

// WAVヘッダから "data" チャンク位置とサンプルレートを解析
static bool seekWavDataChunk(File& f, uint32_t& outSampleRate, uint32_t& outDataBytes) {
  outSampleRate = WAV_SAMPLE_RATE_DEFAULT;
  outDataBytes  = 0;

  uint8_t riff[12];
  if (f.read(riff, 12) != 12) return false;
  if (memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0) {
    // RAW PCM等の場合は先頭に戻す
    f.seek(0);
    outDataBytes = f.size();
    return true;
  }

  while (f.available() >= 8) {
    char chunkId[4];
    uint32_t chunkSize = 0;
    if (f.read((uint8_t*)chunkId, 4) != 4) break;
    if (f.read((uint8_t*)&chunkSize, 4) != 4) break;

    if (memcmp(chunkId, "fmt ", 4) == 0) {
      uint8_t fmtBuf[16];
      size_t toRead = (chunkSize < sizeof(fmtBuf)) ? chunkSize : sizeof(fmtBuf);
      if (f.read(fmtBuf, toRead) == toRead && toRead >= 8) {
        uint32_t sr = 0;
        memcpy(&sr, fmtBuf + 4, sizeof(uint32_t));
        if (sr >= 8000 && sr <= 48000) {
          outSampleRate = sr;
        }
      }
      if (chunkSize > toRead) {
        f.seek(f.position() + (chunkSize - toRead));
      }
    } else if (memcmp(chunkId, "data", 4) == 0) {
      outDataBytes = chunkSize;
      return true;
    } else {
      f.seek(f.position() + chunkSize);
    }
    // 奇数サイズチャンクのパディング調整
    if (chunkSize & 1) f.seek(f.position() + 1);
  }
  return false;
}

static void audioPlaybackTask(void* pvParameters) {
  (void)pvParameters;
  char filepath[32];
  uint8_t bufIdx = 0;

  for (;;) {
    if (xQueueReceive(g_audioQueue, filepath, portMAX_DELAY) == pdTRUE) {
      File f = LittleFS.open(filepath, "r");
      if (!f) {
        Serial.printf("[Audio] Failed to open: %s\n", filepath);
        continue;
      }

      uint32_t sampleRate     = WAV_SAMPLE_RATE_DEFAULT;
      uint32_t remainingBytes = 0;
      if (!seekWavDataChunk(f, sampleRate, remainingBytes)) {
        f.close();
        continue;
      }

      g_isSpeaking = true;

      while (remainingBytes > 0 && f.available()) {
        size_t bytesToRead = AUDIO_CHUNK_SAMPLES * sizeof(int16_t);
        if (bytesToRead > remainingBytes) bytesToRead = remainingBytes;

        int16_t* pcm     = g_pcmBuffers[bufIdx];
        size_t bytesRead = f.read((uint8_t*)pcm, bytesToRead);
        if (bytesRead < sizeof(int16_t)) break;
        remainingBytes -= bytesRead;

        size_t samplesRead = bytesRead / sizeof(int16_t);

        // リアルタイムRMS振幅計算 -> リップシンク開度 (0.0 ~ 1.0)
        uint64_t sumSq = 0;
        for (size_t i = 0; i < samplesRead; ++i) {
          int32_t s = pcm[i];
          sumSq += (uint64_t)(s * s);
        }
        float rms = sqrtf((float)sumSq / (float)samplesRead);
        // VOICEVOX音声の平均音量に合わせて正規化 (感度ゲイン調整)
        float norm = (rms - 350.0f) / 6500.0f;
        if (norm < 0.0f) norm = 0.0f;
        if (norm > 1.0f) norm = 1.0f;
        g_lipSyncLevel = norm;

        // スピーカーの空きバッファが出るまで待機してからキュー投入
        while (M5.Speaker.isPlaying(0) >= 2) {
          vTaskDelay(pdMS_TO_TICKS(4));
        }
        M5.Speaker.playRaw(pcm, samplesRead, sampleRate, false, 1, 0, false);

        bufIdx = (bufIdx + 1) % AUDIO_BUF_COUNT;
        vTaskDelay(pdMS_TO_TICKS(2));
      }

      f.close();
      while (M5.Speaker.isPlaying(0)) {
        vTaskDelay(pdMS_TO_TICKS(10));
      }
      g_lipSyncLevel = 0.0f;
      g_isSpeaking   = false;
    }
  }
}

// 「萌え萌えきゅん！」(moe_0..9.wav) / 「おいしくなーれ！」(oishiku_0..9.wav) ランダム再生
static void playRandomMaidVoice() {
  if (!g_audioQueue) return;
  const bool isMoe = (random(0, 2) == 0);
  const int idx    = random(0, 10);
  char path[32];
  snprintf(path, sizeof(path), "/%s_%d.wav", isMoe ? "moe" : "oishiku", idx);

  // キュー長1を上書き送信（直近のトリガのみ予約し多重キュー積みを抑制）
  xQueueOverwrite(g_audioQueue, path);
  Serial.printf("[Voice] Queued: %s\n", path);
}

// =========================================================
// 5. MaidAvatarRenderer (HTML版 320x240 完全移植クラス)
// =========================================================
class MaidAvatarRenderer {
public:
  Expression expression = Expression::Neutral;

  bool begin(M5GFX* display) {
    _canvas.setColorDepth(16);
    _spriteReady = _canvas.createSprite(320, 240);
    if (!_spriteReady) {
      // PSRAM使用フォールバック
      _canvas.setPsram(true);
      _spriteReady = _canvas.createSprite(320, 240);
    }
    if (!_spriteReady) {
      Serial.println("[Avatar] Failed to allocate 320x240 sprite!");
    } else {
      // スプライトの基準点を中央に設定
      _canvas.setPivot(160.0f, 120.0f);
    }

    // 余白が出る解像度でも馴染むようモニタ全体を肌色で初期化
    if (display) {
      display->fillScreen(toColor565(Palette::BgSkin));
    }

    uint32_t now     = millis();
    _nextBlinkTime   = now + 2500;
    _nextSaccadeTime = now + 1800;
    return _spriteReady;
  }

  void setExpression(Expression expr) {
    expression = expr;
  }

  void update(uint32_t now, bool speaking, float externalLipLevel) {
    // 1. 呼吸揺れ: Math.sin(now * 0.0025) * 2.2
    _breathOffset = sinf((float)now * 0.0025f) * 2.2f;

    // 2. 自動瞬き
    if (_blinkState == BlinkState::Idle && timeReached(now, _nextBlinkTime)) {
      _blinkState = BlinkState::Closing;
    } else if (_blinkState == BlinkState::Closing) {
      _eyeOpenRatio -= 0.28f;
      if (_eyeOpenRatio <= 0.0f) {
        _eyeOpenRatio = 0.0f;
        _blinkState   = BlinkState::Opening;
      }
    } else if (_blinkState == BlinkState::Opening) {
      _eyeOpenRatio += 0.24f;
      if (_eyeOpenRatio >= 1.0f) {
        _eyeOpenRatio  = 1.0f;
        _blinkState    = BlinkState::Idle;
        _nextBlinkTime = now + 2200 + random(0, 3501);
      }
    }

    // 3. 自律視線揺らぎ (サッカード)
    if (timeReached(now, _gazeOverrideUntil) && timeReached(now, _nextSaccadeTime)) {
      float rx         = ((float)random(0, 2001) / 1000.0f) - 1.0f; // -1.0 ~ +1.0
      float ry         = ((float)random(0, 2001) / 1000.0f) - 1.0f;
      _targetGazeX     = rx * 6.0f;
      _targetGazeY     = ry * 3.0f;
      _nextSaccadeTime = now + 1500 + random(0, 2801);
    }
    _gazeX += (_targetGazeX - _gazeX) * 0.15f;
    _gazeY += (_targetGazeY - _gazeY) * 0.15f;

    // 4. リップシンク (実波形RMS優先・無音時はサイン波フォールバック補助)
    if (speaking) {
      float target = externalLipLevel;
      if (target < 0.05f) {
        target = fabsf(sinf((float)now * 0.022f)) * 0.45f;
      }
      _mouthOpenRatio = _mouthOpenRatio * 0.35f + target * 0.65f;
      if (_mouthOpenRatio > 1.0f) _mouthOpenRatio = 1.0f;
    } else {
      _mouthOpenRatio *= 0.65f;
      if (_mouthOpenRatio < 0.02f) _mouthOpenRatio = 0.0f;
    }
  }

  void draw(M5GFX* display) {
    if (!_spriteReady || !display) return;

    const int w    = 320;
    const float by = _breathOffset;

    // 1. 肌色背景
    _canvas.fillScreen(toColor565(Palette::BgSkin));

    // 2. メイド用装飾 (カチューシャ + 左右リボン)
    drawMaidHeadband(w, by);

    // 3. 頬染め (Happy時のみ)
    if (expression == Expression::Happy) {
      uint16_t cheekCol = toColor565(Palette::CheekBlended);
      _canvas.fillEllipse(74, (int)roundf(158.0f + by), 22, 11, cheekCol);
      _canvas.fillEllipse(246, (int)roundf(158.0f + by), 22, 11, cheekCol);
    }

    // 4. 眉
    drawEyebrows(by);

    // 5. 目 + 目尻上側まつげ
    drawEye(98.0f + _gazeX, 126.0f + _gazeY + by, true);
    drawEye(222.0f + _gazeX, 126.0f + _gazeY + by, false);

    // 6. 口
    drawMouth(160.0f + _gazeX * 0.3f, 178.0f + _gazeY * 0.3f + by);

    // モニタ中央へ一括転送
    const int dw = display->width();
    const int dh = display->height();
    if (dw == 320 && dh == 240) {
      // 320x240 モニタ時は最速パス
      _canvas.pushSprite(display, 0, 0);
    } else {
      // 解像度が異なる場合はアスペクト比を維持して中央にフィット
      const float scaleX = (float)dw / 320.0f;
      const float scaleY = (float)dh / 240.0f;
      const float scale  = (scaleX < scaleY) ? scaleX : scaleY;
      _canvas.pushRotateZoom(display, dw * 0.5f, dh * 0.5f, 0.0f, scale, scale);
    }
  }

private:
  M5Canvas   _canvas;
  bool       _spriteReady       = false;
  float      _eyeOpenRatio      = 1.0f;
  float      _mouthOpenRatio    = 0.0f;
  float      _gazeX             = 0.0f;
  float      _gazeY             = 0.0f;
  float      _targetGazeX       = 0.0f;
  float      _targetGazeY       = 0.0f;
  float      _breathOffset      = 0.0f;
  uint32_t   _nextBlinkTime     = 0;
  BlinkState _blinkState        = BlinkState::Idle;
  uint32_t   _nextSaccadeTime   = 0;
  uint32_t   _gazeOverrideUntil = 0;

  // RGB888 -> RGB565 (16bit) 変換ヘルパー
  uint16_t toColor565(uint32_t rgb888) const {
    return _canvas.color565(
      (uint8_t)((rgb888 >> 16) & 0xFF),
      (uint8_t)((rgb888 >> 8)  & 0xFF),
      (uint8_t)( rgb888        & 0xFF)
    );
  }

  // ラウンドキャップ付き太線描画ヘルパー
  void drawThickRoundLine(float x0, float y0, float x1, float y1, float thickness, uint32_t rgb888) {
    uint16_t col = toColor565(rgb888);
    float dx     = x1 - x0;
    float dy     = y1 - y0;
    float dist   = sqrtf(dx * dx + dy * dy);
    int steps    = (int)ceilf(dist);
    if (steps < 1) steps = 1;
    int r = (int)roundf(thickness * 0.5f);
    if (r < 1) r = 1;

    for (int i = 0; i <= steps; ++i) {
      float t  = (float)i / (float)steps;
      float px = x0 + dx * t;
      float py = y0 + dy * t;
      _canvas.fillCircle((int)roundf(px), (int)roundf(py), r, col);
    }
  }

  // 2次ベジェ曲線 (quadraticCurveTo 互換・ラウンドキャップ太線)
  void drawQuadraticBezier(float x0, float y0, float cx, float cy, float x1, float y1,
                           float thickness, uint32_t rgb888, int segments = 14) {
    float prevX = x0;
    float prevY = y0;
    for (int i = 1; i <= segments; ++i) {
      float t   = (float)i / (float)segments;
      float inv = 1.0f - t;
      float nx  = inv * inv * x0 + 2.0f * inv * t * cx + t * t * x1;
      float ny  = inv * inv * y0 + 2.0f * inv * t * cy + t * t * y1;
      drawThickRoundLine(prevX, prevY, nx, ny, thickness, rgb888);
      prevX = nx;
      prevY = ny;
    }
  }

  // HTML Canvas ctx.arc(cx, cy, r, startRad, endRad) 互換 (時計回り・0rad=右・ラウンドキャップ対応)
  void drawThickArcRad(float cx, float cy, float radius, float startRad, float endRad,
                       float thickness, uint32_t rgb888, bool roundCaps = true) {
    uint16_t col   = toColor565(rgb888);
    float startDeg = startRad * 180.0f / (float)M_PI;
    float endDeg   = endRad   * 180.0f / (float)M_PI;
    float r0       = radius - thickness * 0.5f;
    float r1       = radius + thickness * 0.5f;
    if (r0 < 0.0f) r0 = 0.0f;

    _canvas.fillArc((int)roundf(cx), (int)roundf(cy),
                    (int)roundf(r0), (int)roundf(r1),
                    startDeg, endDeg, col);

    if (roundCaps) {
      int capR = (int)roundf(thickness * 0.5f);
      int sx   = (int)roundf(cx + cosf(startRad) * radius);
      int sy   = (int)roundf(cy + sinf(startRad) * radius);
      int ex   = (int)roundf(cx + cosf(endRad)   * radius);
      int ey   = (int)roundf(cy + sinf(endRad)   * radius);
      _canvas.fillCircle(sx, sy, capR, col);
      _canvas.fillCircle(ex, ey, capR, col);
    }
  }

  void drawMaidHeadband(int w, float by) {
    const float cx = w * 0.5f;
    const float cy = 155.0f + by;

    // 1. フリル影アーチ: r=142, lineWidth=22, 1.18π ~ 1.82π
    drawThickArcRad(cx, cy, 142.0f, (float)M_PI * 1.18f, (float)M_PI * 1.82f, 22.0f, Palette::LaceShadow, false);

    // 2. 白レースの丸フリル連続配置: deg 212 ~ 328 step 7.5, r=148, circle r=9
    uint16_t whiteCol = toColor565(Palette::LaceWhite);
    for (float deg = 212.0f; deg <= 328.01f; deg += 7.5f) {
      float rad = deg * (float)M_PI / 180.0f;
      int fx    = (int)roundf(cx + cosf(rad) * 148.0f);
      int fy    = (int)roundf(cy + sinf(rad) * 148.0f);
      _canvas.fillCircle(fx, fy, 9, whiteCol);
    }

    // 3. メイン白バンド: r=138, lineWidth=16, 1.18π ~ 1.82π
    drawThickArcRad(cx, cy, 138.0f, (float)M_PI * 1.18f, (float)M_PI * 1.82f, 16.0f, Palette::LaceWhite, false);

    // 4. 左右リボン: (48, 52, -0.35rad), (272, 52, +0.35rad)
    drawSideRibbon(48.0f, 52.0f + by, -0.35f);
    drawSideRibbon(272.0f, 52.0f + by, 0.35f);
  }

  void drawSideRibbon(float cx, float cy, float rot) {
    uint16_t ribCol = toColor565(Palette::Ribbon);
    const float c   = cosf(rot);
    const float s   = sinf(rot);

    auto rotX = [&](float lx, float ly) -> int { return (int)roundf(cx + lx * c - ly * s); };
    auto rotY = [&](float lx, float ly) -> int { return (int)roundf(cy + lx * s + ly * c); };

    // 左羽: (0,0) - (-16,-9) - (-14,9)
    _canvas.fillTriangle(
      rotX(0, 0),    rotY(0, 0),
      rotX(-16, -9), rotY(-16, -9),
      rotX(-14, 9),  rotY(-14, 9),
      ribCol
    );
    // 右羽: (0,0) - (16,-9) - (14,9)
    _canvas.fillTriangle(
      rotX(0, 0),   rotY(0, 0),
      rotX(16, -9), rotY(16, -9),
      rotX(14, 9),  rotY(14, 9),
      ribCol
    );
    // 中心結び目: r=4.5
    _canvas.fillCircle((int)roundf(cx), (int)roundf(cy), 5, ribCol);
  }

  void drawEyebrows(float by) {
    const float leftX  = 98.0f  + _gazeX * 0.4f;
    const float rightX = 222.0f + _gazeX * 0.4f;
    float y            = 92.0f  + _gazeY * 0.4f + by;
    float tilt         = 0.0f;

    if (expression == Expression::Angry) {
      tilt = 9.0f;
      y += 4.0f;
    } else if (expression == Expression::Sad) {
      tilt = -9.0f;
      y += 2.0f;
    } else if (expression == Expression::Doubt) {
      tilt = -5.0f;
    } else if (expression == Expression::Happy) {
      y -= 4.0f;
    } else if (expression == Expression::Sleepy) {
      y += 5.0f;
    }

    // 左眉
    drawQuadraticBezier(
      leftX - 18.0f, y - tilt,
      leftX,         y - 6.0f,
      leftX + 18.0f, y + tilt,
      3.5f, Palette::Eye
    );

    // 右眉
    float rightOffset = (expression == Expression::Doubt) ? -5.0f : 0.0f;
    drawQuadraticBezier(
      rightX - 18.0f, y + tilt + rightOffset,
      rightX,         y - 6.0f + rightOffset,
      rightX + 18.0f, y - tilt + rightOffset,
      3.5f, Palette::Eye
    );
  }

  void drawEyelashes(float x, float y, bool isLeft, EyelashMode mode, float openRatio) {
    const float dir = isLeft ? -1.0f : 1.0f; // 左目は-X方向，右目は+X方向が目尻

    if (mode == EyelashMode::Happy) {
      float baseX = x + dir * 13.5f;
      float baseY = y - 1.5f;
      drawQuadraticBezier(baseX, baseY, baseX + dir * 5.0f, baseY - 3.0f, baseX + dir * 8.5f, baseY - 7.5f, 3.0f, Palette::Eye, 10);
      drawQuadraticBezier(baseX - dir * 2.5f, baseY - 4.0f, baseX + dir * 2.0f, baseY - 8.0f, baseX + dir * 4.5f, baseY - 12.0f, 2.4f, Palette::Eye, 10);
    } else if (mode == EyelashMode::Closed) {
      float baseX = x + dir * 14.5f;
      float baseY = y;
      drawQuadraticBezier(baseX, baseY, baseX + dir * 4.5f, baseY - 1.0f, baseX + dir * 7.5f, baseY - 5.0f, 2.8f, Palette::Eye, 10);
      drawQuadraticBezier(baseX - dir * 3.0f, baseY - 0.5f, baseX + dir * 1.0f, baseY - 4.0f, baseX + dir * 3.5f, baseY - 7.5f, 2.2f, Palette::Eye, 10);
    } else {
      const float rx = 14.0f;
      const float ry = 18.0f * openRatio;

      // 主まつげ
      float x1 = x + dir * (rx * 0.82f);
      float y1 = y - ry * 0.52f;
      drawQuadraticBezier(
        x1, y1,
        x1 + dir * 5.5f, y1 - 2.5f - openRatio * 1.5f,
        x1 + dir * 9.0f, y1 - 6.5f - openRatio * 2.5f,
        3.0f, Palette::Eye, 10
      );

      // 副まつげ
      float x2 = x + dir * (rx * 0.55f);
      float y2 = y - ry * 0.80f;
      drawQuadraticBezier(
        x2, y2,
        x2 + dir * 4.0f, y2 - 3.5f - openRatio * 1.5f,
        x2 + dir * 6.5f, y2 - 7.5f - openRatio * 2.0f,
        2.3f, Palette::Eye, 10
      );
    }
  }

  void drawEye(float x, float y, bool isLeft) {
    // Happy時はにっこりアーチ目 + まつげ
    if (expression == Expression::Happy) {
      drawThickArcRad(x, y + 6.0f, 16.0f, (float)M_PI * 1.15f, (float)M_PI * 1.85f, 5.0f, Palette::Eye, true);
      drawEyelashes(x, y, isLeft, EyelashMode::Happy, 1.0f);
      return;
    }

    // Sleepy・Doubt時の開眼補正
    float open = _eyeOpenRatio;
    if (expression == Expression::Sleepy) {
      if (open > 0.14f) open = 0.14f;
    } else if (expression == Expression::Doubt && !isLeft) {
      if (open > 0.65f) open = 0.65f;
    }

    // 閉じ目ライン + まつげ
    if (open <= 0.08f) {
      drawThickRoundLine(x - 16.0f, y, x + 16.0f, y, 4.0f, Palette::Eye);
      drawEyelashes(x, y, isLeft, EyelashMode::Closed, 0.0f);
      return;
    }

    // 開眼時の黒目楕円
    uint16_t eyeCol = toColor565(Palette::Eye);
    int rx          = 14;
    int ry          = (int)roundf(18.0f * open);
    if (ry < 1) ry  = 1;
    _canvas.fillEllipse((int)roundf(x), (int)roundf(y), rx, ry, eyeCol);

    // 白ハイライト
    if (open > 0.45f) {
      uint16_t whiteCol = toColor565(Palette::LaceWhite);
      int hrY           = (int)roundf(4.2f * open);
      if (hrY < 1) hrY  = 1;
      _canvas.fillEllipse((int)roundf(x - 4.0f), (int)roundf(y - 5.0f * open), 4, hrY, whiteCol);
    }

    // 目尻上側まつげ
    drawEyelashes(x, y, isLeft, EyelashMode::Open, open);
  }

  void drawMouth(float x, float y) {
    const float open = _mouthOpenRatio;

    // 発話・開口時: 口内色つき楕円 + 輪郭線
    if (open > 0.12f) {
      int mw              = (int)roundf(14.0f + open * 6.0f);
      int mh              = (int)roundf(5.0f  + open * 13.0f);
      int cx              = (int)roundf(x);
      int cy              = (int)roundf(y);
      uint16_t outlineCol = toColor565(Palette::Eye);
      uint16_t innerCol   = toColor565(Palette::MouthInner);

      // 3.8px相当の外枠として先に大きめ楕円を描き，内側を口内色で塗る
      _canvas.fillEllipse(cx, cy, mw + 2, mh + 2, outlineCol);
      _canvas.fillEllipse(cx, cy, (mw - 2 > 1) ? (mw - 2) : 1, (mh - 2 > 1) ? (mh - 2) : 1, innerCol);
      return;
    }

    // 閉口時: 表情別ライン
    if (expression == Expression::Happy) {
      drawThickArcRad(x, y - 4.0f, 15.0f, 0.15f * (float)M_PI, 0.85f * (float)M_PI, 3.8f, Palette::Eye, true);
    } else if (expression == Expression::Angry || expression == Expression::Sad) {
      drawThickArcRad(x, y + 10.0f, 13.0f, 1.20f * (float)M_PI, 1.80f * (float)M_PI, 3.8f, Palette::Eye, true);
    } else if (expression == Expression::Doubt) {
      drawThickRoundLine(x - 11.0f, y + 2.0f, x + 11.0f, y - 2.0f, 3.8f, Palette::Eye);
    } else if (expression == Expression::Sleepy) {
      drawThickArcRad(x, y + 2.0f, 5.0f, 0.0f, 2.0f * (float)M_PI, 3.8f, Palette::Eye, false);
    } else {
      drawThickArcRad(x, y - 3.0f, 11.0f, 0.20f * (float)M_PI, 0.80f * (float)M_PI, 3.8f, Palette::Eye, true);
    }
  }
};

// =========================================================
// 6. アプリケーション状態遷移 (圧力センサ / BtnA 連動)
// =========================================================
enum class MaidState : uint8_t {
  IdleNeutral = 0, // 待機中
  DrawingHeart,    // 圧力ON: ハート描画中 (Angry)
  FinishedHappy    // 圧力OFF直後: ほっとした顔 (Happy) + ランダム発話
};

static MaidAvatarRenderer g_avatar;
static MaidState          g_state          = MaidState::IdleNeutral;
static uint32_t           g_happyUntilTime = 0;
static bool               g_pressureLatched = false;

// 圧力センサ入力判定 (GPIO32 アナログ値・ヒステリシス付き または 本体タッチ BtnA 押下中)
static bool isPressureActive() {
  if (M5.BtnA.isPressed()) {
    g_pressureLatched = true;
    return true;
  }

  int raw = analogRead(PIN_PRESSURE_SENSOR);
  if (PRESSURE_ACTIVE_HIGH) {
    if (!g_pressureLatched && raw >= PRESSURE_ANALOG_THRESH) {
      g_pressureLatched = true;
    } else if (g_pressureLatched && raw <= (PRESSURE_ANALOG_THRESH - PRESSURE_HYSTERESIS)) {
      g_pressureLatched = false;
    }
  } else {
    if (!g_pressureLatched && raw <= PRESSURE_ANALOG_THRESH) {
      g_pressureLatched = true;
    } else if (g_pressureLatched && raw >= (PRESSURE_ANALOG_THRESH + PRESSURE_HYSTERESIS)) {
      g_pressureLatched = false;
    }
  }
  return g_pressureLatched;
}

// =========================================================
// 7. Arduino エントリポイント
// =========================================================
void setup() {
  auto cfg = M5.config();
  cfg.external_speaker.hat_spk = false;
  M5.begin(cfg);
  Serial.begin(115200);
  randomSeed(esp_random());

  // 圧力センサピン設定 (GPIO32 は入力専用ADCピン)
  pinMode(PIN_PRESSURE_SENSOR, INPUT);
  analogReadResolution(12);

  // スピーカー初期化
  auto spkCfg             = M5.Speaker.config();
  spkCfg.sample_rate      = WAV_SAMPLE_RATE_DEFAULT;
  spkCfg.task_pinned_core = APP_CPU_NUM;
  M5.Speaker.config(spkCfg);
  M5.Speaker.begin();
  M5.Speaker.setVolume(190); // 0〜255 (実機音量に応じて調整)

  // LittleFS マウント
  if (!LittleFS.begin(false)) {
    Serial.println("[FS] LittleFS mount failed! Did you run 'Upload Filesystem Image'?");
  } else {
    Serial.println("[FS] LittleFS mounted successfully.");
  }

  // 非同期音声再生タスク起動 (スタック 8192 確保)
  g_audioQueue = xQueueCreate(1, sizeof(char[32]));
  xTaskCreatePinnedToCore(
    audioPlaybackTask,
    "MaidAudioTask",
    8192,
    nullptr,
    2,
    nullptr,
    PRO_CPU_NUM
  );

  // アバター描画バッファ初期化
  M5.Display.setRotation(1);
  g_avatar.begin(&M5.Display);
  g_avatar.setExpression(Expression::Neutral);
}

void loop() {
  const uint32_t frameStart = millis();
  M5.update();
  const bool pressed = isPressureActive();

  // --- 状態遷移マシン ---
  switch (g_state) {
    case MaidState::IdleNeutral:
      if (pressed) {
        g_state = MaidState::DrawingHeart;
        g_avatar.setExpression(Expression::Angry);
        Serial.println("[State] Idle -> DrawingHeart (Angry)");
      }
      break;

    case MaidState::DrawingHeart:
      if (!pressed) {
        // 圧力解放 (ハート描画完了) -> Happy遷移 + ランダム発話
        g_state          = MaidState::FinishedHappy;
        g_happyUntilTime = frameStart + HAPPY_HOLD_MS;
        g_avatar.setExpression(Expression::Happy);
        playRandomMaidVoice();
        Serial.println("[State] DrawingHeart -> FinishedHappy (Happy + Voice)");
      }
      break;

    case MaidState::FinishedHappy:
      if (pressed) {
        // Happy中に再度描き始めた場合は即 Angry へ遷移
        g_state = MaidState::DrawingHeart;
        g_avatar.setExpression(Expression::Angry);
        Serial.println("[State] FinishedHappy -> DrawingHeart (Angry)");
      } else if (timeReached(frameStart, g_happyUntilTime) && !g_isSpeaking) {
        // 発話完了かつ一定時間経過で Neutral に復帰
        g_state = MaidState::IdleNeutral;
        g_avatar.setExpression(Expression::Neutral);
        Serial.println("[State] FinishedHappy -> IdleNeutral (Neutral)");
      }
      break;
  }

  // デバッグ補助: BtnBで表情順送りテスト，BtnCで単発ボイス再生テスト
  if (M5.BtnB.wasClicked()) {
    uint8_t nextExpr = ((uint8_t)g_avatar.expression + 1) % 6;
    g_avatar.setExpression((Expression)nextExpr);
  }
  if (M5.BtnC.wasClicked()) {
    playRandomMaidVoice();
  }

  // --- アバター更新 & 描画 (~33fps 固定周期) ---
  g_avatar.update(frameStart, g_isSpeaking, g_lipSyncLevel);
  g_avatar.draw(&M5.Display);

  const uint32_t elapsed = millis() - frameStart;
  if (elapsed < FRAME_INTERVAL_MS) {
    delay(FRAME_INTERVAL_MS - elapsed);
  }
}