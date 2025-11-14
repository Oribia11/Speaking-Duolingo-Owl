#pragma once
#include <Arduino.h>
#include <FS.h>

// Metadata we extract from a WAV file
struct WavLoc {
  uint32_t fmt_ofs = 0, fmt_size = 0;
  uint32_t data_ofs = 0, data_size = 0;
  uint16_t audio_fmt = 0, channels = 0, bits_per_sample = 0;
  uint32_t sample_rate = 0;
};

// (This header is currently here for compatibility with your earlier code.
// The actual WAV parsing is implemented locally inside audio_wav.cpp as a small helper.
// If you later want a standalone scanner, you can move that parser here and make it
// reusable across multiple audio backends.)
