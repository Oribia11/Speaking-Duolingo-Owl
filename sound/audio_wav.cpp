// ===============================
// File: audio_wav.cpp
// ===============================
#include "audio_wav.h"
#include <driver/i2s.h>
#include <driver/gpio.h>

// -------- YOUR ESP32-S2 I2S PINS --------
#ifndef I2S_BCLK
#define I2S_BCLK   14   // BCLK
#endif
#ifndef I2S_LRCLK
#define I2S_LRCLK  15   // LRCK / WS
#endif
#ifndef I2S_DOUT
#define I2S_DOUT   13   // DOUT -> DAC/amp DIN
#endif

#define I2S_PORT I2S_NUM_0

// -------- WAV HEADER PARSE --------
struct WavHeader {
  uint32_t sampleRate = 0;
  uint16_t channels = 0;
  uint16_t bitsPerSample = 0;
  uint32_t dataOffset = 0;
  uint32_t dataSize = 0;
};

static inline uint32_t rd32(const uint8_t* p){ return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24); }
static inline uint16_t rd16(const uint8_t* p){ return (uint16_t)p[0] | ((uint16_t)p[1]<<8); }

static bool readExactly(File& f, void* buf, size_t n) {
  uint8_t* p = (uint8_t*)buf; size_t got = 0;
  while (got < n) {
    int r = f.read(p + got, n - got);
    if (r <= 0) return false;
    got += r; yield();
  }
  return true;
}

static bool parseWav(File& f, WavHeader& out) {
  f.seek(0, SeekSet);
  uint8_t riff[12];
  if (!readExactly(f, riff, sizeof(riff))) return false;
  if (memcmp(riff, "RIFF", 4) || memcmp(riff + 8, "WAVE", 4)) { Serial.println("Not a WAVE"); return false; }

  bool gotFmt=false, gotData=false;
  uint32_t fmt_sr=0; uint16_t fmt_ch=0, fmt_bps=0, fmt_af=0;

  while (f.available()) {
    uint8_t hdr[8];
    if (!readExactly(f, hdr, 8)) break;
    uint32_t id = rd32(hdr);
    uint32_t sz = rd32(hdr + 4);
    uint32_t pos = f.position();

    if (id == 0x20746D66) { // "fmt "
      if (sz < 16) { Serial.println("fmt too small"); return false; }
      uint8_t fm[16];
      if (!readExactly(f, fm, 16)) return false;
      fmt_af = rd16(fm+0);
      fmt_ch = rd16(fm+2);
      fmt_sr = rd32(fm+4);
      fmt_bps = rd16(fm+14);
      if (sz > 16) f.seek(pos + sz, SeekSet);
      gotFmt = true;
    } else if (id == 0x61746164) { // "data"
      out.dataOffset = f.position();
      out.dataSize   = sz;
      f.seek(out.dataOffset, SeekSet);
      gotData = true;
    } else {
      f.seek(pos + sz, SeekSet);
    }
    if (gotFmt && gotData) break;
    yield();
  }

  if (!gotFmt || !gotData) { Serial.println("Missing fmt/data"); return false; }
  if (fmt_af != 1) { Serial.printf("Unsupported WAV fmt=%u (need PCM)\n", fmt_af); return false; }

  out.sampleRate    = fmt_sr;
  out.channels      = fmt_ch;
  out.bitsPerSample = fmt_bps;
  return true;
}

// -------- I2S INIT --------
static bool validOutputPin(gpio_num_t pin){ return GPIO_IS_VALID_OUTPUT_GPIO(pin); }

void audioInit() {
  if (!validOutputPin((gpio_num_t)I2S_BCLK) ||
      !validOutputPin((gpio_num_t)I2S_LRCLK) ||
      !validOutputPin((gpio_num_t)I2S_DOUT)) {
    Serial.println("I2S pin error: one or more pins are not output-capable on ESP32-S2.");
    Serial.printf("Configured BCLK=%d LRCLK=%d DOUT=%d\n", I2S_BCLK, I2S_LRCLK, I2S_DOUT);
  }

  i2s_config_t cfg = {
    .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
    .sample_rate = 44100,
    .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
    .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT,
    .communication_format = I2S_COMM_FORMAT_STAND_MSB,
    .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
    .dma_buf_count = 8,
    .dma_buf_len = 512,
    .use_apll = false,
    .tx_desc_auto_clear = true,
    .fixed_mclk = 0
  };
  esp_err_t e = i2s_driver_install(I2S_PORT, &cfg, 0, nullptr);
  if (e != ESP_OK) { Serial.printf("i2s_driver_install failed: %d\n", e); return; }

  i2s_pin_config_t pins = {
    .bck_io_num   = I2S_BCLK,
    .ws_io_num    = I2S_LRCLK,
    .data_out_num = I2S_DOUT,
    .data_in_num  = I2S_PIN_NO_CHANGE
  };
  e = i2s_set_pin(I2S_PORT, &pins);
  if (e != ESP_OK) {
    Serial.printf("i2s_set_pin failed: %d (check BCLK=%d LRCLK=%d DOUT=%d wiring)\n", e, I2S_BCLK, I2S_LRCLK, I2S_DOUT);
  } else {
    i2s_zero_dma_buffer(I2S_PORT);
    Serial.printf("I2S ready: BCLK=%d  LRCLK=%d  DOUT=%d\n", I2S_BCLK, I2S_LRCLK, I2S_DOUT);
  }
}

// -------- STREAM WAV (STATIC BUFFERS: avoid stack canary) --------
static const size_t IN_CHUNK  = 1024;      // bytes read per iteration
static uint8_t      inBuf[IN_CHUNK];
static int16_t      outBuf[IN_CHUNK * 2];  // worst-case expansion to 16-bit stereo

bool playWav(const char* path) {
  File f = LittleFS.open(path, "r");
  if (!f) { Serial.printf("playWav: can't open %s\n", path); return false; }

  WavHeader h;
  if (!parseWav(f, h)) { Serial.printf("playWav: bad WAV header in %s\n", path); f.close(); return false; }
  if (!(h.bitsPerSample == 16 || h.bitsPerSample == 8)) {
    Serial.printf("Unsupported bit depth: %u\n", h.bitsPerSample); f.close(); return false;
  }

  // Always output 16-bit stereo to I2S
  i2s_set_sample_rates(I2S_PORT, h.sampleRate);
  f.seek(h.dataOffset, SeekSet);

  const uint8_t inBps   = h.bitsPerSample / 8;
  const uint8_t inFrame = inBps * h.channels;

  size_t remain = h.dataSize;
  while (remain > 0) {
    size_t req = (remain > IN_CHUNK) ? IN_CHUNK : remain;
    int r = f.read(inBuf, req);
    if (r <= 0) break;
    remain -= r;

    size_t inSamples = r / inFrame;
    size_t outSamples = 0;
    const uint8_t* p = inBuf;

    for (size_t i=0; i<inSamples; ++i) {
      int16_t L=0, R=0;
      if (h.bitsPerSample == 16) {
        if (h.channels == 1) {
          int16_t s = (int16_t)(p[0] | (p[1] << 8)); L = R = s; p += 2;
        } else {
          int16_t sL = (int16_t)(p[0] | (p[1] << 8));
          int16_t sR = (int16_t)(p[2] | (p[3] << 8));
          L = sL; R = sR; p += 4;
        }
      } else { // 8-bit unsigned
        if (h.channels == 1) {
          int16_t s = ((int)p[0] - 128) << 8; L = R = s; p += 1;
        } else {
          int16_t sL = ((int)p[0] - 128) << 8;
          int16_t sR = ((int)p[1] - 128) << 8;
          L = sL; R = sR; p += 2;
        }
      }
      outBuf[outSamples++] = L;
      outBuf[outSamples++] = R;

      if (outSamples >= (sizeof(outBuf)/sizeof(outBuf[0]) - 4)) {
        size_t bytes = outSamples * sizeof(int16_t);
        size_t written = 0;
        const uint8_t* bp = (const uint8_t*)outBuf;
        while (written < bytes) {
          size_t chunk = 0;
          i2s_write(I2S_PORT, bp + written, bytes - written, &chunk, portMAX_DELAY);
          written += chunk;
          yield();
        }
        outSamples = 0;
      }
    }

    if (outSamples) {
      size_t bytes = outSamples * sizeof(int16_t);
      size_t written = 0;
      const uint8_t* bp = (const uint8_t*)outBuf;
      while (written < bytes) {
        size_t chunk = 0;
        i2s_write(I2S_PORT, bp + written, bytes - written, &chunk, portMAX_DELAY);
        written += chunk;
        yield();
      }
    }
    yield();
  }

  i2s_zero_dma_buffer(I2S_PORT);
  f.close();
  return true;
}
