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
