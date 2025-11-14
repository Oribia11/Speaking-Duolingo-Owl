// ===============================
// File: audio_wav.h
// ===============================
#pragma once
#include <Arduino.h>
#include <FS.h>
#include <LittleFS.h>

// Initialize I2S (ESP32-S2 → external I2S DAC/amp)
void audioInit();

// Play a WAV from LittleFS path (PCM 8/16-bit, mono/stereo). Returns true on success.
bool playWav(const char* path);
