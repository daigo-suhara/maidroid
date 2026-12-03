#include "AudioLipsync.h"
#include <M5Unified.h>
#include <LittleFS.h>
#include <math.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <string.h>

namespace AudioLipsync {

static constexpr uint32_t WAV_SAMPLE_RATE_DEFAULT = 16000;
static constexpr size_t AUDIO_CHUNK_SAMPLES = 512;
static constexpr size_t AUDIO_BUF_COUNT = 3;

static QueueHandle_t s_audioQueue = nullptr;
static volatile float s_lipSyncLevel = 0.0f;
static volatile bool s_isSpeaking = false;
static int16_t s_pcmBuffers[AUDIO_BUF_COUNT][AUDIO_CHUNK_SAMPLES];

static bool seekWavDataChunk(File& f, uint32_t& outSampleRate, uint32_t& outDataBytes) {
  outSampleRate = WAV_SAMPLE_RATE_DEFAULT;
  outDataBytes = 0;

  uint8_t riff[12];
  if (f.read(riff, sizeof(riff)) != sizeof(riff)) return false;
  if (memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0) return false;

  while (f.available() >= 8) {
    char chunkId[4];
    uint32_t chunkSize = 0;
    if (f.read((uint8_t*)chunkId, 4) != 4) break;
    if (f.read((uint8_t*)&chunkSize, 4) != 4) break;

    if (memcmp(chunkId, "fmt ", 4) == 0) {
      uint8_t fmtBuf[16];
      const size_t toRead = (chunkSize < sizeof(fmtBuf)) ? chunkSize : sizeof(fmtBuf);
      if (f.read(fmtBuf, toRead) != toRead) return false;

      uint16_t audioFormat = 0;
      memcpy(&audioFormat, fmtBuf, sizeof(audioFormat));
      if (audioFormat != 1) {
        Serial.println("[Audio] Only PCM WAV is supported.");
        return false;
      }

      uint32_t sampleRate = 0;
      if (toRead >= 8) {
        memcpy(&sampleRate, fmtBuf + 4, sizeof(sampleRate));
        if (sampleRate >= 8000 && sampleRate <= 48000) {
          outSampleRate = sampleRate;
        }
      }

      if (chunkSize > toRead) f.seek(f.position() + (chunkSize - toRead));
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
        s_isSpeaking = false;
        continue;
      }

      uint32_t sampleRate = WAV_SAMPLE_RATE_DEFAULT;
      uint32_t remainingBytes = 0;
      if (!seekWavDataChunk(f, sampleRate, remainingBytes)) {
        Serial.printf("[Audio] Invalid WAV: %s\n", filepath);
        f.close();
        s_isSpeaking = false;
        continue;
      }

      s_isSpeaking = true;
      while (remainingBytes > 0 && f.available()) {
        size_t bytesToRead = AUDIO_CHUNK_SAMPLES * sizeof(int16_t);
        if (bytesToRead > remainingBytes) bytesToRead = remainingBytes;

        int16_t* pcm = s_pcmBuffers[bufIdx];
        const size_t bytesRead = f.read((uint8_t*)pcm, bytesToRead);
        if (bytesRead < sizeof(int16_t)) break;
        remainingBytes -= bytesRead;

        const size_t samplesRead = bytesRead / sizeof(int16_t);
        uint64_t sumSq = 0;
        for (size_t i = 0; i < samplesRead; ++i) {
          const int32_t sample = pcm[i];
          sumSq += (uint64_t)(sample * sample);
        }

        const float rms = sqrtf((float)sumSq / (float)samplesRead);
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
      s_isSpeaking = false;
    }
  }
}

void begin(uint8_t volume) {
  auto spkCfg = M5.Speaker.config();
  spkCfg.sample_rate = WAV_SAMPLE_RATE_DEFAULT;
  spkCfg.task_pinned_core = APP_CPU_NUM;
  M5.Speaker.config(spkCfg);
  M5.Speaker.begin();
  M5.Speaker.setVolume(volume);

  s_audioQueue = xQueueCreate(1, sizeof(char[32]));
  if (!s_audioQueue) {
    Serial.println("[Audio] Failed to create playback queue.");
    return;
  }

  xTaskCreatePinnedToCore(
    audioPlaybackTask,
    "MaidAudioTask",
    8192,
    nullptr,
    2,
    nullptr,
    PRO_CPU_NUM
  );
}

void playRandomMaidVoice() {
  if (!s_audioQueue) return;

  const bool isMoe = random(0, 2) == 0;
  const int idx = random(0, 10);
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
