#pragma once

#include <Arduino.h>

namespace AudioLipsync {

// スピーカーおよび Core 0 非同期WAV再生タスク初期化 (Stack 8192)
void begin(uint8_t volume = 190);

// 「萌え萌えきゅん！」(moe_0..9.wav) / 「おいしくなーれ！」(oishiku_0..9.wav) をランダム再生
void playRandomMaidVoice();

// 現在の発話状態・リアルタイムRMSリップシンク開度 (0.0 ~ 1.0)
bool  isSpeaking();
float getLipSyncLevel();

} // namespace AudioLipsync
```[cite: 3]

---

### 5. `src/AudioLipsync.cpp`

```cpp
#include "AudioLipsync.h"
#include <M5Unified.h>
#include <LittleFS.h>
#include <math.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

namespace AudioLipsync {

static constexpr uint32_t WAV_SAMPLE_RATE_DEFAULT = 16000;
static constexpr size_t   AUDIO_CHUNK_SAMPLES     = 512; // 32ms相当 @16kHz
static constexpr size_t   AUDIO_BUF_COUNT         = 3;   // トリプルバッファで途切れ防止

static QueueHandle_t  s_audioQueue   = nullptr;
static volatile float s_lipSyncLevel = 0.0f;
static volatile bool  s_isSpeaking   = false;
static int16_t        s_pcmBuffers[AUDIO_BUF_COUNT][AUDIO_CHUNK_SAMPLES];

static bool seekWavDataChunk(File& f, uint32_t& outSampleRate, uint32_t& outDataBytes) {
  outSampleRate = WAV_SAMPLE_RATE_DEFAULT;
  outDataBytes  = 0;

  uint8_t riff[12];
  if (f.read(riff, 12) != 12) return false;
  if (memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0) {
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
    if (chunkSize & 1) f.seek(f.position() + 1);
  }
  return false;
}

static void audioPlaybackTask(void* pvParameters) {
  (void)pvParameters;
  char filepath[32];
  uint8_t bufIdx = 0;

  for (;;) {
    if (xQueueReceive(s_audioQueue, filepath, portMAX_DELAY) == pdTRUE) {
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

      s_isSpeaking = true;

      while (remainingBytes > 0 && f.available()) {
        size_t bytesToRead = AUDIO_CHUNK_SAMPLES * sizeof(int16_t);
        if (bytesToRead > remainingBytes) bytesToRead = remainingBytes;

        int16_t* pcm     = s_pcmBuffers[bufIdx];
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
        float rms  = sqrtf((float)sumSq / (float)samplesRead);
        float norm = (rms - 350.0f) / 6500.0f;
        if (norm < 0.0f) norm = 0.0f;
        if (norm > 1.0f) norm = 1.0f;
        s_lipSyncLevel = norm;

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
      s_lipSyncLevel = 0.0f;
      s_isSpeaking   = false;
    }
  }
}

void begin(uint8_t volume) {
  auto spkCfg             = M5.Speaker.config();
  spkCfg.sample_rate      = WAV_SAMPLE_RATE_DEFAULT;
  spkCfg.task_pinned_core = APP_CPU_NUM;
  M5.Speaker.config(spkCfg);
  M5.Speaker.begin();
  M5.Speaker.setVolume(volume);

  s_audioQueue = xQueueCreate(1, sizeof(char[32]));
  xTaskCreatePinnedToCore(
    audioPlaybackTask,
    "MaidAudioTask",
    8192,
    nullptr,
    2,
    nullptr,
    PRO_CPU_NUM // Core 0
  );
}

void playRandomMaidVoice() {
  if (!s_audioQueue) return;
  const bool isMoe = (random(0, 2) == 0);
  const int  idx   = random(0, 10);
  char path[32];
  snprintf(path, sizeof(path), "/%s_%d.wav", isMoe ? "moe" : "oishiku", idx);

  xQueueOverwrite(s_audioQueue, path);
  Serial.printf("[Voice] Queued: %s\n", path);
}

bool isSpeaking() {
  return s_isSpeaking;
}

float getLipSyncLevel() {
  return s_lipSyncLevel;
}

} // namespace AudioLipsync