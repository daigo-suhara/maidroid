#pragma once

#include <Arduino.h>

namespace AudioLipsync {

void begin(uint8_t volume = 190);
void playRandomMaidVoice();
bool isSpeaking();
float getLipSyncLevel();

} // namespace AudioLipsync
