#include "MaidAvatar.h"
#include <math.h>

static constexpr int AVATAR_OFFSET_Y = 6;

bool MaidAvatarRenderer::begin(M5GFX* display) {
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
    _canvas.setPivot(160.0f, 120.0f);
  }

  if (display) {
    display->fillScreen(toColor565(Palette::BgSkin));
  }

  uint32_t now     = millis();
  _nextBlinkTime   = now + 2500;
  _nextSaccadeTime = now + 1800;
  return _spriteReady;
}

void MaidAvatarRenderer::setExpression(Expression expr) {
  expression = expr;
}

void MaidAvatarRenderer::update(uint32_t now, bool speaking, float externalLipLevel) {
  // 1. 呼吸揺れ: sin(now * 0.0025) * 2.2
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
    float rx         = ((float)random(0, 2001) / 1000.0f) - 1.0f;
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

void MaidAvatarRenderer::draw(M5GFX* display) {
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
    _canvas.pushSprite(display, 0, AVATAR_OFFSET_Y);
  } else {
    const float scaleX = (float)dw / 320.0f;
    const float scaleY = (float)dh / 240.0f;
    const float scale  = (scaleX < scaleY) ? scaleX : scaleY;
    _canvas.pushRotateZoom(display, dw * 0.5f, dh * 0.5f + AVATAR_OFFSET_Y, 0.0f, scale, scale);
  }
}

uint16_t MaidAvatarRenderer::toColor565(uint32_t rgb888) const {
  return _canvas.color565(
    (uint8_t)((rgb888 >> 16) & 0xFF),
    (uint8_t)((rgb888 >> 8)  & 0xFF),
    (uint8_t)( rgb888        & 0xFF)
  );
}

void MaidAvatarRenderer::drawThickRoundLine(float x0, float y0, float x1, float y1,
                                            float thickness, uint32_t rgb888) {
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

void MaidAvatarRenderer::drawQuadraticBezier(float x0, float y0, float cx, float cy, float x1, float y1,
                                             float thickness, uint32_t rgb888, int segments) {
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

void MaidAvatarRenderer::drawThickArcRad(float cx, float cy, float radius, float startRad, float endRad,
                                         float thickness, uint32_t rgb888, bool roundCaps) {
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

void MaidAvatarRenderer::drawMaidHeadband(int w, float by) {
  const float cx = w * 0.5f;
  const float cy = 155.0f + by;

  // 1. フリル影アーチ
  drawThickArcRad(cx, cy, 142.0f, (float)M_PI * 1.18f, (float)M_PI * 1.82f, 22.0f, Palette::LaceShadow, false);

  // 2. 白レースの丸フリル連続配置
  uint16_t whiteCol = toColor565(Palette::LaceWhite);
  for (float deg = 212.0f; deg <= 328.01f; deg += 7.5f) {
    float rad = deg * (float)M_PI / 180.0f;
    int fx    = (int)roundf(cx + cosf(rad) * 148.0f);
    int fy    = (int)roundf(cy + sinf(rad) * 148.0f);
    _canvas.fillCircle(fx, fy, 9, whiteCol);
  }

  // 3. メイン白バンド
  drawThickArcRad(cx, cy, 138.0f, (float)M_PI * 1.18f, (float)M_PI * 1.82f, 16.0f, Palette::LaceWhite, false);

  // 4. 左右リボン
  drawSideRibbon(48.0f, 52.0f + by, -0.35f);
  drawSideRibbon(272.0f, 52.0f + by, 0.35f);
}

void MaidAvatarRenderer::drawSideRibbon(float cx, float cy, float rot) {
  uint16_t ribCol = toColor565(Palette::Ribbon);
  const float c   = cosf(rot);
  const float s   = sinf(rot);

  auto rotX = [&](float lx, float ly) -> int { return (int)roundf(cx + lx * c - ly * s); };
  auto rotY = [&](float lx, float ly) -> int { return (int)roundf(cy + lx * s + ly * c); };

  _canvas.fillTriangle(
    rotX(0, 0),    rotY(0, 0),
    rotX(-16, -9), rotY(-16, -9),
    rotX(-14, 9),  rotY(-14, 9),
    ribCol
  );
  _canvas.fillTriangle(
    rotX(0, 0),   rotY(0, 0),
    rotX(16, -9), rotY(16, -9),
    rotX(14, 9),  rotY(14, 9),
    ribCol
  );
  _canvas.fillCircle((int)roundf(cx), (int)roundf(cy), 5, ribCol);
}

void MaidAvatarRenderer::drawEyebrows(float by) {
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

  drawQuadraticBezier(
    leftX - 18.0f, y - tilt,
    leftX,         y - 6.0f,
    leftX + 18.0f, y + tilt,
    3.5f, Palette::Eye
  );

  float rightOffset = (expression == Expression::Doubt) ? -5.0f : 0.0f;
  drawQuadraticBezier(
    rightX - 18.0f, y + tilt + rightOffset,
    rightX,         y - 6.0f + rightOffset,
    rightX + 18.0f, y - tilt + rightOffset,
    3.5f, Palette::Eye
  );
}

void MaidAvatarRenderer::drawEyelashes(float x, float y, bool isLeft, EyelashMode mode, float openRatio) {
  const float dir = isLeft ? -1.0f : 1.0f;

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

    float x1 = x + dir * (rx * 0.82f);
    float y1 = y - ry * 0.52f;
    drawQuadraticBezier(
      x1, y1,
      x1 + dir * 5.5f, y1 - 2.5f - openRatio * 1.5f,
      x1 + dir * 9.0f, y1 - 6.5f - openRatio * 2.5f,
      3.0f, Palette::Eye, 10
    );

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

void MaidAvatarRenderer::drawEye(float x, float y, bool isLeft) {
  if (expression == Expression::Happy) {
    drawThickArcRad(x, y + 6.0f, 16.0f, (float)M_PI * 1.15f, (float)M_PI * 1.85f, 5.0f, Palette::Eye, true);
    drawEyelashes(x, y, isLeft, EyelashMode::Happy, 1.0f);
    return;
  }

  float open = _eyeOpenRatio;
  if (expression == Expression::Sleepy) {
    if (open > 0.14f) open = 0.14f;
  } else if (expression == Expression::Doubt && !isLeft) {
    if (open > 0.65f) open = 0.65f;
  }

  if (open <= 0.08f) {
    drawThickRoundLine(x - 16.0f, y, x + 16.0f, y, 4.0f, Palette::Eye);
    drawEyelashes(x, y, isLeft, EyelashMode::Closed, 0.0f);
    return;
  }

  uint16_t eyeCol = toColor565(Palette::Eye);
  int rx          = 14;
  int ry          = (int)roundf(18.0f * open);
  if (ry < 1) ry  = 1;
  _canvas.fillEllipse((int)roundf(x), (int)roundf(y), rx, ry, eyeCol);

  if (open > 0.45f) {
    uint16_t whiteCol = toColor565(Palette::LaceWhite);
    int hrY           = (int)roundf(4.2f * open);
    if (hrY < 1) hrY  = 1;
    _canvas.fillEllipse((int)roundf(x - 4.0f), (int)roundf(y - 5.0f * open), 4, hrY, whiteCol);
  }

  drawEyelashes(x, y, isLeft, EyelashMode::Open, open);
}

void MaidAvatarRenderer::drawMouth(float x, float y) {
  const float open = _mouthOpenRatio;

  if (open > 0.12f) {
    int mw              = (int)roundf(14.0f + open * 6.0f);
    int mh              = (int)roundf(5.0f  + open * 13.0f);
    int cx              = (int)roundf(x);
    int cy              = (int)roundf(y);
    uint16_t outlineCol = toColor565(Palette::Eye);
    uint16_t innerCol   = toColor565(Palette::MouthInner);

    _canvas.fillEllipse(cx, cy, mw + 2, mh + 2, outlineCol);
    _canvas.fillEllipse(cx, cy, (mw - 2 > 1) ? (mw - 2) : 1, (mh - 2 > 1) ? (mh - 2) : 1, innerCol);
    return;
  }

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