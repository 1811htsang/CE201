//ANCHOR - Khai báo thư viện chuẩn
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

//ANCHOR - Khai báo thư viện uEDP
#include "uedp_core.h"
#include "uedp_fcr.h"
#include "uedp_fsm.h"
#include "uedp_itnlog.h"
#include "uedp_msg.h"
#include "uedp_ocesvc.h"
#include "uedp_task.h"
#include "uedp_timer.h"
#include "kiss_fftr.h"
#include "mfcc.h"
#include "pal_storage.h"
  #if defined(LINUX_PLATFORM)
  #include "specific.h"
  typedef specific_i2s_event_t app_i2s_event_t;
  #define APP_I2S_RX_DONE      SPECIFIC_I2S_RX_DONE
  #define APP_I2S_RX_ERROR     SPECIFIC_I2S_RX_ERROR
  #define APP_I2S_RX_HALF_DONE SPECIFIC_I2S_RX_HALF_DONE
  #define APP_MEMORY_BARRIER() __sync_synchronize()
  static inline void fn_platform_i2s_set_callback(specific_i2s_rx_callback_t cb) {
    specific_i2s_set_rx_callback(cb);
  }
  static inline RETR_STAT fn_platform_i2s_start(ui32 *buffer, ui16 words) {
    return specific_i2s_rx_start(buffer, words);
  }
  static inline RETR_STAT fn_platform_i2s_stop(void) {
    return specific_i2s_rx_stop();
  }
  static inline void fn_platform_led_set(bool on) {
    specific_led_set(on);
  }
  static inline ui32 fn_platform_capture_timeout_ms(void) {
    return specific_acquisition_timeout_ms();
  }
#else
  #include "stm32h723.h"
  typedef stm32h723_i2s_event_t app_i2s_event_t;
  #define APP_I2S_RX_DONE      STM32H723_I2S_RX_DONE
  #define APP_I2S_RX_ERROR     STM32H723_I2S_RX_ERROR
  #define APP_I2S_RX_HALF_DONE STM32H723_I2S_RX_HALF_DONE
  #define APP_MEMORY_BARRIER() __DMB()
  static inline void fn_platform_i2s_set_callback(stm32h723_i2s_rx_cb_t cb) {
    stm32h723_i2s_set_rx_callback(cb);
  }
  static inline RETR_STAT fn_platform_i2s_start(ui32 *buffer, ui16 words) {
    return stm32h723_i2s_rx_start(buffer, words);
  }
  static inline RETR_STAT fn_platform_i2s_stop(void) {
    return stm32h723_i2s_rx_stop();
  }
  static inline void fn_platform_led_set(bool on) {
    stm32h723_led_set(on);
  }
  static inline ui32 fn_platform_capture_timeout_ms(void) {
    return 10500U;
  }
#endif

//ANCHOR - Khai báo thư viện hệ thống
#include "pal_logdp.h"
#include "pal_memrp.h"
#include "pal_rprintf.h"

//ANCHOR - Khai báo thư viện app
#include "app_cfg.h"
#include "app_decl.h"

#if defined(LINUX_PLATFORM)
#define APP_PLATFORM_SIMULATION 1
#else
#define APP_PLATFORM_SIMULATION 0
#endif

#define I2S_DMA_SAMPLES              2048U
#define I2S_SAMPLE_RATE              32000U
#define RECORDING_SECONDS            10U
#define RECORDING_SAMPLES            (I2S_SAMPLE_RATE * RECORDING_SECONDS)
#define I2S_DMA_HALF_WORDS           (I2S_DMA_SAMPLES / 2U)
#define I2S_DMA_HALF_SAMPLE_LENGTH   I2S_DMA_HALF_WORDS
#define I2S_AUDIO_BLOCK_SAMPLES      (I2S_DMA_HALF_WORDS / 2U)
#define I2S_AUDIO_QUEUE_BLOCKS       8U
#define FFT_SIZE                     1024U
#define FFT_BINS                     ((FFT_SIZE / 2U) + 1U)
#define MFCC_WS_BYTES                (104U * 1024U)
#define RECORD_RING_SAMPLES          16384U
#define STORAGE_WRITE_SAMPLES        2048U
#define STORAGE_IO_BYTES             (STORAGE_WRITE_SAMPLES * sizeof(i16))

#define RECORD_BIN_NAME              "i2s_32k_10s.bin"
#define RECORD_WAV_NAME              "i2s_32k_10s.wav"
#define RECORD_CSV_NAME              "i2s_32k_10s.csv"
#define RECORD_FFT_CSV_NAME          "i2s_32k_fft.csv"
#define RECORD_MFCC_TXT_NAME         "i2s_32k_mfcc.txt"
#define APP_DMA_BUFFER               __attribute__((section(".dma_buffer"), aligned(32)))

sta vol ui8 gdp_acq_error;
sta vol ui32 gdp_sample_count = 0U;
 static const char* app_fatal_reason = "I2S audio queue or task error";

__attribute__((section(".dma_buffer"), aligned(32)))
sta ui32 i2s_buffer[I2S_DMA_SAMPLES];
sta i16 dsp_buffer[FFT_SIZE];
sta i16 audio_block_queue[I2S_AUDIO_QUEUE_BLOCKS][I2S_AUDIO_BLOCK_SAMPLES];
sta vol ui8 audio_queue_head = 0U;
sta vol ui8 audio_queue_tail = 0U;
sta i32 callback_prev_raw16 = 0;
sta vol i32 gdp_capture_peak = 0;

sta kiss_fftr_cfg fft_cfg = NULL;
sta ui8 fft_work_mem[16384] __attribute__((aligned(8)));
sta size_t fft_work_mem_size = sizeof(fft_work_mem);
sta float hann_win[FFT_SIZE];
sta float fft_in[FFT_SIZE];
sta kiss_fft_cpx fft_out[FFT_BINS];
sta float gda_avg_mag[FFT_BINS];
sta float gda_mfcc_out[13];
sta ui32 gda_fft_frame_count = 0U;
sta mfcc_context_t mfcc_ctx;
sta mfcc_config_t mfcc_cfg;
sta ui8 mfcc_ws[MFCC_WS_BYTES] __attribute__((aligned(4)));
sta float frame_f32[FFT_SIZE];
sta i16 record_ring[RECORD_RING_SAMPLES];
sta vol ui32 record_ring_head = 0U;
sta vol ui32 record_ring_tail = 0U;
sta vol ui8 record_capture_stopped = 0U;
sta vol ui8 record_file_open = 0U;
sta vol ui8 record_storage_mounted = 0U;
sta vol ui8 record_start_pending = 0U;
sta vol ui8 record_export_complete = 0U;
sta pal_storage_file_t record_bin_file = NULL;
sta float fft_export_loudest[FFT_BINS];

sta bool fn_storage_begin_recording(void);
sta bool fn_storage_pump_recording(void);
sta bool fn_storage_work_pending(void);
sta void fn_storage_abort(void);
sta bool fn_storage_generate_outputs(void);
sta bool fn_storage_write_exact(pal_storage_file_t file, const void* data, size_t size);
sta void fn_write_le16(ui8* dst, ui16 value);
sta void fn_write_le32(ui8* dst, ui32 value);
sta bool fn_format_fixed2(char* buffer, size_t size, float value);
sta void fn_storage_ocesvc_handler(ocesvc_t* service);
sta void fn_itnlog_ocesvc_handler(ocesvc_t* service);

sta ocesvc_t storage_ocesvc = {
  .dbugid = 1U,
  .state = OCESVC_STATE_IDLE,
  .handler = fn_storage_ocesvc_handler,
  .context = NULL,
  .next = NULL
};
sta ocesvc_t itnlog_ocesvc = {
  .dbugid = 2U,
  .state = OCESVC_STATE_IDLE,
  .handler = fn_itnlog_ocesvc_handler,
  .context = NULL,
  .next = NULL
};

sta i32 fn_decode_I2S_24bit(ui32 raw_sample) {
  return (i32)raw_sample >> 8;
}

sta void fn_fatal(const char* reason) {
  if (reason != NULL) {
    app_fatal_reason = reason;
  }
  gdp_acq_error = 1U;
}

sta const i16* fn_i2s_get_pending_block(void) {
  if (audio_queue_tail == audio_queue_head) {
    return NULL;
  }
  return audio_block_queue[audio_queue_tail];
}

sta void fn_i2s_release_pending_block(void) {
  APP_MEMORY_BARRIER();
  audio_queue_tail = (ui8)((audio_queue_tail + 1U) & (I2S_AUDIO_QUEUE_BLOCKS - 1U));
}

sta void fn_i2s_rx_callback(app_i2s_event_t event) {
  if (event == APP_I2S_RX_ERROR) {
    gdp_acq_error = 1U;
    (void)uedp_task_norm_post_isr(TASK_NORM_ACQ, SIG_DMA_ERROR);
    return;
  }

  ui32 word_offset = (event == APP_I2S_RX_DONE) ? I2S_DMA_HALF_WORDS : 0U;
  ui8 next_head = (ui8)((audio_queue_head + 1U) & (I2S_AUDIO_QUEUE_BLOCKS - 1U));
  if (next_head == audio_queue_tail) {
    gdp_acq_error = 1U;
    (void)uedp_task_norm_post_isr(TASK_NORM_ACQ, SIG_DMA_ERROR);
    return;
  }

  i16* queued = audio_block_queue[audio_queue_head];
  for (ui32 sample = 0U; sample < I2S_AUDIO_BLOCK_SAMPLES; ++sample) {
    ui32 word = word_offset + (sample * 2U);
    i32 left = fn_decode_I2S_24bit(i2s_buffer[word]) >> 8;
    i32 right = fn_decode_I2S_24bit(i2s_buffer[word + 1U]) >> 8;
    i32 raw16;
    if ((left == 0) && (right == 0)) {
      raw16 = callback_prev_raw16;
    } else {
      raw16 = (left != 0) ? left : right;
      callback_prev_raw16 = raw16;
    }
    queued[sample] = (i16)raw16;
  }
  APP_MEMORY_BARRIER();
  audio_queue_head = next_head;
  if (uedp_task_norm_post_isr(TASK_NORM_ACQ, SIG_DMA_CALL) != STAT_OK) {
    gdp_acq_error = 1U;
  }
}

sta bool fn_storage_write_exact(pal_storage_file_t file, const void* data, size_t size) {
  size_t written = 0U;
  return pal_storage_write(file, data, size, &written) == STAT_OK && written == size;
}

sta void fn_write_le16(ui8* dst, ui16 value) {
  dst[0] = (ui8)(value & 0xFFU);
  dst[1] = (ui8)(value >> 8);
}

sta void fn_write_le32(ui8* dst, ui32 value) {
  dst[0] = (ui8)(value & 0xFFU);
  dst[1] = (ui8)((value >> 8) & 0xFFU);
  dst[2] = (ui8)((value >> 16) & 0xFFU);
  dst[3] = (ui8)((value >> 24) & 0xFFU);
}

sta bool fn_format_fixed2(char* buffer, size_t size, float value) {
  i32 scaled = (i32)lroundf(value * 100.0f);
  i32 absolute = (scaled < 0) ? -scaled : scaled;
  int count = snprintf(buffer, size, "%s%ld.%02ld", (scaled < 0) ? "-" : "",
                       (long)(absolute / 100), (long)(absolute % 100));
  return count >= 0 && (size_t)count < size;
}

sta bool fn_storage_begin_recording(void) {
  if (pal_storage_mount() != STAT_OK) return false;
  record_storage_mounted = 1U;
  if (pal_storage_open(RECORD_BIN_NAME,
                       PAL_STORAGE_WRITE | PAL_STORAGE_CREATE | PAL_STORAGE_TRUNCATE,
                       &record_bin_file) != STAT_OK) {
    (void)pal_storage_unmount();
    record_storage_mounted = 0U;
    return false;
  }
  record_file_open = 1U;
  record_export_complete = 0U;
  record_capture_stopped = 0U;
  record_ring_head = 0U;
  record_ring_tail = 0U;
  gdp_sample_count = 0U;
  return true;
}

sta bool fn_storage_pump_recording(void) {
  APP_DMA_BUFFER sta ui8 write_buffer[STORAGE_IO_BYTES];

  if (record_file_open == 0U || record_export_complete != 0U) return true;

  ui32 head = record_ring_head;
  ui32 tail = record_ring_tail;
  ui32 available = (head - tail) & (RECORD_RING_SAMPLES - 1U);
  if (available >= STORAGE_WRITE_SAMPLES ||
      (record_capture_stopped != 0U && available > 0U)) {
    ui32 count = (available > STORAGE_WRITE_SAMPLES) ? STORAGE_WRITE_SAMPLES : available;
    for (ui32 i = 0U; i < count; ++i) {
      fn_write_le16(&write_buffer[i * 2U], (ui16)record_ring[(tail + i) & (RECORD_RING_SAMPLES - 1U)]);
    }
    if (!fn_storage_write_exact(record_bin_file, write_buffer, (size_t)count * 2U)) {
      fn_fatal("Writing capture BIN failed");
      return false;
    }
    tail = (tail + count) & (RECORD_RING_SAMPLES - 1U);
    record_ring_tail = tail;
    available = (head - tail) & (RECORD_RING_SAMPLES - 1U);
  }

  if (record_capture_stopped != 0U && available == 0U) {
    if (pal_storage_close(&record_bin_file) != STAT_OK) {
      record_file_open = 0U;
      fn_fatal("Closing capture BIN failed");
      return false;
    }
    record_file_open = 0U;
    if (!fn_storage_generate_outputs()) {
      fn_fatal("Generating capture output files failed");
      (void)pal_storage_unmount();
      record_storage_mounted = 0U;
      return false;
    }
    if (pal_storage_unmount() != STAT_OK) {
      fn_fatal("Unmounting capture storage failed");
      return false;
    }
    record_storage_mounted = 0U;
    record_export_complete = 1U;
    uedp_itnlog_log(pal_sys_get_tick(), ITNLOG_LEVEL_INFO, ITNLOG_TAG_PAL,
                    "[STORE] BIN/WAV/CSV/FFT/MFCC output files saved.");
  }
  return true;
}

sta bool fn_storage_work_pending(void) {
  ui32 available = (record_ring_head - record_ring_tail) & (RECORD_RING_SAMPLES - 1U);
  return record_start_pending != 0U ||
         (record_file_open != 0U &&
          (available >= STORAGE_WRITE_SAMPLES || record_capture_stopped != 0U));
}

sta void fn_storage_abort(void) {
  if (record_file_open != 0U) {
    (void)pal_storage_close(&record_bin_file);
    record_file_open = 0U;
  }
  if (record_storage_mounted != 0U) {
    (void)pal_storage_unmount();
    record_storage_mounted = 0U;
  }
}

sta void fn_storage_ocesvc_handler(ocesvc_t* service) {
  if (gdp_acq_error != 0U) {
    fn_storage_abort();
    record_start_pending = 0U;
    return;
  }
  if (record_start_pending != 0U) {
    record_start_pending = 0U;
    if (!fn_storage_begin_recording()) {
      fn_fatal("Mount/open capture BIN via storage OCE failed");
      return;
    }
    uedp_msg_t* ready_msg = uedp_msg_alloc(TASK_NORM_ACQ, SIG_STORAGE_READY, 0U);
    if (ready_msg == NULL || uedp_task_norm_post_msg(TASK_NORM_ACQ, ready_msg) != STAT_OK) {
      if (ready_msg != NULL) uedp_msg_free(ready_msg);
      fn_fatal("Posting storage-ready signal failed");
    }
    return;
  }
  (void)fn_storage_pump_recording();
  if (gdp_acq_error != 0U) {
    fn_storage_abort();
    return;
  }
  if (gdp_acq_error == 0U && fn_storage_work_pending()) {
    (void)ocesvc_set_ready(service);
  }
}

sta void fn_itnlog_ocesvc_handler(ocesvc_t* service) {
  (void)service;
  uedp_itnlog_dump();
}

sta bool fn_generate_wav_file(void) {
  pal_storage_file_t input = NULL;
  pal_storage_file_t output = NULL;
  APP_DMA_BUFFER sta ui8 copy_buffer[4096];
  APP_DMA_BUFFER sta ui8 header[44];
  size_t bytes_read = 0U;
  ui32 data_bytes = gdp_sample_count * (ui32)sizeof(i16);
  bool ok = false;

  memset(header, 0, sizeof(header));
  memcpy(&header[0], "RIFF", 4U);
  fn_write_le32(&header[4], 36U + data_bytes);
  memcpy(&header[8], "WAVEfmt ", 8U);
  fn_write_le32(&header[16], 16U);
  fn_write_le16(&header[20], 1U);
  fn_write_le16(&header[22], 1U);
  fn_write_le32(&header[24], I2S_SAMPLE_RATE);
  fn_write_le32(&header[28], I2S_SAMPLE_RATE * 2U);
  fn_write_le16(&header[32], 2U);
  fn_write_le16(&header[34], 16U);
  memcpy(&header[36], "data", 4U);
  fn_write_le32(&header[40], data_bytes);

  if (pal_storage_open(RECORD_BIN_NAME, PAL_STORAGE_READ, &input) != STAT_OK ||
      pal_storage_open(RECORD_WAV_NAME,
                       PAL_STORAGE_WRITE | PAL_STORAGE_CREATE | PAL_STORAGE_TRUNCATE,
                       &output) != STAT_OK ||
      !fn_storage_write_exact(output, header, sizeof(header))) goto cleanup;

  for (;;) {
    if (pal_storage_read(input, copy_buffer, sizeof(copy_buffer), &bytes_read) != STAT_OK) goto cleanup;
    if (bytes_read == 0U) break;
    if (!fn_storage_write_exact(output, copy_buffer, bytes_read)) goto cleanup;
  }
  ok = true;

cleanup:
  if (input != NULL && pal_storage_close(&input) != STAT_OK) ok = false;
  if (output != NULL && pal_storage_close(&output) != STAT_OK) ok = false;
  return ok;
}

sta bool fn_generate_sample_csv(void) {
  pal_storage_file_t input = NULL;
  pal_storage_file_t output = NULL;
  APP_DMA_BUFFER sta ui8 pcm_bytes[1024];
  APP_DMA_BUFFER sta char csv_buffer[4096];
  static const char header[] = "sample_index,sample_16bit\r\n";
  ui32 sample_index = 0U;
  bool ok = false;

  if (pal_storage_open(RECORD_BIN_NAME, PAL_STORAGE_READ, &input) != STAT_OK ||
      pal_storage_open(RECORD_CSV_NAME,
                       PAL_STORAGE_WRITE | PAL_STORAGE_CREATE | PAL_STORAGE_TRUNCATE,
                       &output) != STAT_OK ||
      !fn_storage_write_exact(output, header, sizeof(header) - 1U)) goto cleanup;

  for (;;) {
    size_t bytes_read = 0U;
    if (pal_storage_read(input, pcm_bytes, sizeof(pcm_bytes), &bytes_read) != STAT_OK) goto cleanup;
    if (bytes_read == 0U) break;
    if ((bytes_read % 2U) != 0U) goto cleanup;
    size_t pos = 0U;
    for (size_t i = 0U; i < bytes_read; i += 2U) {
      ui16 raw = (ui16)pcm_bytes[i] | ((ui16)pcm_bytes[i + 1U] << 8);
      i32 sample = (raw & 0x8000U) ? (i32)raw - 65536 : (i32)raw;
      int count = snprintf(&csv_buffer[pos], sizeof(csv_buffer) - pos,
                           "%lu,%ld\r\n", (unsigned long)sample_index++, (long)sample);
      if (count < 0 || (size_t)count >= sizeof(csv_buffer) - pos) goto cleanup;
      pos += (size_t)count;
      if (sizeof(csv_buffer) - pos < 32U) {
        if (!fn_storage_write_exact(output, csv_buffer, pos)) goto cleanup;
        pos = 0U;
      }
    }
    if (pos > 0U && !fn_storage_write_exact(output, csv_buffer, pos)) goto cleanup;
  }
  ok = (sample_index == gdp_sample_count);

cleanup:
  if (input != NULL && pal_storage_close(&input) != STAT_OK) ok = false;
  if (output != NULL && pal_storage_close(&output) != STAT_OK) ok = false;
  return ok;
}

sta bool fn_generate_fft_csv(void) {
  pal_storage_file_t input = NULL;
  pal_storage_file_t output = NULL;
  APP_DMA_BUFFER sta ui8 pcm_bytes[FFT_SIZE * 2U];
  APP_DMA_BUFFER sta char csv_buffer[4096];
  sta i16 pcm[FFT_SIZE];
  sta float window[FFT_SIZE];
  sta float fft_input[FFT_SIZE];
  sta kiss_fft_cpx fft_output[FFT_BINS];
  static const char header[] = "bin,freq_hz,avg_mag,loudest_mag,avg_dbfs\r\n";
  ui32 frame_count = 0U;
  float max_rms = -1.0f;
  bool ok = false;
  const float two_pi = 6.28318530718f;

  if (fft_cfg == NULL) goto cleanup;
  memset(gda_avg_mag, 0, sizeof(gda_avg_mag));
  memset(fft_export_loudest, 0, sizeof(fft_export_loudest));
  for (ui32 i = 0U; i < FFT_SIZE; ++i) {
    window[i] = 0.5f * (1.0f - cosf(two_pi * (float)i / (float)(FFT_SIZE - 1U)));
  }
  if (pal_storage_open(RECORD_BIN_NAME, PAL_STORAGE_READ, &input) != STAT_OK ||
      pal_storage_open(RECORD_FFT_CSV_NAME,
                       PAL_STORAGE_WRITE | PAL_STORAGE_CREATE | PAL_STORAGE_TRUNCATE,
                       &output) != STAT_OK ||
      !fn_storage_write_exact(output, header, sizeof(header) - 1U)) goto cleanup;

  for (;;) {
    size_t bytes_read = 0U;
    if (pal_storage_read(input, pcm_bytes, sizeof(pcm_bytes), &bytes_read) != STAT_OK) goto cleanup;
    if (bytes_read < sizeof(pcm_bytes)) break;
    float sum_squared = 0.0f;
    for (ui32 i = 0U; i < FFT_SIZE; ++i) {
      ui16 raw = (ui16)pcm_bytes[2U * i] | ((ui16)pcm_bytes[2U * i + 1U] << 8);
      i32 sample = (raw & 0x8000U) ? (i32)raw - 65536 : (i32)raw;
      pcm[i] = (i16)sample;
      sum_squared += (float)sample * (float)sample;
      fft_input[i] = (float)sample * window[i];
    }
    kiss_fftr(fft_cfg, fft_input, fft_output);
    float rms = sqrtf(sum_squared / (float)FFT_SIZE);
    bool is_loudest = rms > max_rms;
    if (is_loudest) max_rms = rms;
    for (ui32 bin = 0U; bin < FFT_BINS; ++bin) {
      float real = fft_output[bin].r;
      float imag = fft_output[bin].i;
      float magnitude = sqrtf(real * real + imag * imag);
      float scale = (bin == 0U || bin == FFT_BINS - 1U)
          ? 2.0f / (float)FFT_SIZE : 4.0f / (float)FFT_SIZE;
      float amplitude = magnitude * scale;
      gda_avg_mag[bin] += amplitude;
      if (is_loudest) fft_export_loudest[bin] = amplitude;
    }
    frame_count++;
  }
  if (frame_count > 0U) {
    for (ui32 bin = 0U; bin < FFT_BINS; ++bin) gda_avg_mag[bin] /= (float)frame_count;
  }

  size_t pos = 0U;
  char average[24], loudest[24], dbfs_text[24];
  for (ui32 bin = 0U; bin < FFT_BINS; ++bin) {
    ui32 frequency_x100 = (bin * I2S_SAMPLE_RATE * 100U) / FFT_SIZE;
    float dbfs = 20.0f * log10f((gda_avg_mag[bin] / 32768.0f) + 1.0e-7f);
    if (!fn_format_fixed2(average, sizeof(average), gda_avg_mag[bin]) ||
        !fn_format_fixed2(loudest, sizeof(loudest), fft_export_loudest[bin]) ||
        !fn_format_fixed2(dbfs_text, sizeof(dbfs_text), dbfs)) goto cleanup;
    int count = snprintf(&csv_buffer[pos], sizeof(csv_buffer) - pos,
                         "%lu,%lu.%02lu,%s,%s,%s\r\n", (unsigned long)bin,
                         (unsigned long)(frequency_x100 / 100U),
                         (unsigned long)(frequency_x100 % 100U),
                         average, loudest, dbfs_text);
    if (count < 0 || (size_t)count >= sizeof(csv_buffer) - pos) goto cleanup;
    pos += (size_t)count;
    if (sizeof(csv_buffer) - pos < 128U) {
      if (!fn_storage_write_exact(output, csv_buffer, pos)) goto cleanup;
      pos = 0U;
    }
  }
  if (pos > 0U && !fn_storage_write_exact(output, csv_buffer, pos)) goto cleanup;
  ok = true;

cleanup:
  if (input != NULL && pal_storage_close(&input) != STAT_OK) ok = false;
  if (output != NULL && pal_storage_close(&output) != STAT_OK) ok = false;
  return ok;
}

sta bool fn_generate_mfcc_txt(void) {
  pal_storage_file_t input = NULL;
  pal_storage_file_t output = NULL;
  APP_DMA_BUFFER sta ui8 pcm_bytes[512U * sizeof(i16)];
  APP_DMA_BUFFER sta char text_buffer[2048];
  sta float frame[FFT_SIZE];
  sta float coefficients[40];
  static const char header[] =
      "# MFCC output (fs=32000Hz, n_fft=1024, hop=512, n_mels=40, n_mfcc=13)\r\n"
      "# frame_idx, c0, c1, c2, c3, c4, c5, c6, c7, c8, c9, c10, c11, c12\r\n";
  bool ok = false;
  ui32 frame_index = 0U;
  size_t bytes_read = 0U;

  if (mfcc_init(&mfcc_ctx, &mfcc_cfg, mfcc_ws, sizeof(mfcc_ws)) != MFCC_OK ||
      pal_storage_open(RECORD_BIN_NAME, PAL_STORAGE_READ, &input) != STAT_OK ||
      pal_storage_open(RECORD_MFCC_TXT_NAME,
                       PAL_STORAGE_WRITE | PAL_STORAGE_CREATE | PAL_STORAGE_TRUNCATE,
                       &output) != STAT_OK ||
      !fn_storage_write_exact(output, header, sizeof(header) - 1U)) goto cleanup;

  for (ui32 half = 0U; half < 2U; ++half) {
    if (pal_storage_read(input, pcm_bytes, sizeof(pcm_bytes), &bytes_read) != STAT_OK ||
        bytes_read != sizeof(pcm_bytes)) goto cleanup;
    for (ui32 i = 0U; i < 512U; ++i) {
      ui16 raw = (ui16)pcm_bytes[2U * i] | ((ui16)pcm_bytes[2U * i + 1U] << 8);
      i32 sample = (raw & 0x8000U) ? (i32)raw - 65536 : (i32)raw;
      frame[half * 512U + i] = (float)sample;
    }
  }

  size_t text_pos = 0U;
  for (;;) {
    if (mfcc_compute_frame(&mfcc_ctx, frame, coefficients) != MFCC_OK) goto cleanup;
    int count = snprintf(&text_buffer[text_pos], sizeof(text_buffer) - text_pos,
                         "%lu", (unsigned long)frame_index);
    if (count < 0 || (size_t)count >= sizeof(text_buffer) - text_pos) goto cleanup;
    text_pos += (size_t)count;
    for (ui32 coefficient = 0U; coefficient < mfcc_cfg.n_mfcc; ++coefficient) {
      char value[24];
      if (!fn_format_fixed2(value, sizeof(value), coefficients[coefficient])) goto cleanup;
      count = snprintf(&text_buffer[text_pos], sizeof(text_buffer) - text_pos, ",%s", value);
      if (count < 0 || (size_t)count >= sizeof(text_buffer) - text_pos) goto cleanup;
      text_pos += (size_t)count;
    }
    count = snprintf(&text_buffer[text_pos], sizeof(text_buffer) - text_pos, "\r\n");
    if (count < 0 || (size_t)count >= sizeof(text_buffer) - text_pos) goto cleanup;
    text_pos += (size_t)count;
    frame_index++;
    if (sizeof(text_buffer) - text_pos < 256U) {
      if (!fn_storage_write_exact(output, text_buffer, text_pos)) goto cleanup;
      text_pos = 0U;
    }

    memmove(frame, &frame[512], 512U * sizeof(float));
    if (pal_storage_read(input, pcm_bytes, sizeof(pcm_bytes), &bytes_read) != STAT_OK) goto cleanup;
    if (bytes_read != sizeof(pcm_bytes)) break;
    for (ui32 i = 0U; i < 512U; ++i) {
      ui16 raw = (ui16)pcm_bytes[2U * i] | ((ui16)pcm_bytes[2U * i + 1U] << 8);
      i32 sample = (raw & 0x8000U) ? (i32)raw - 65536 : (i32)raw;
      frame[512U + i] = (float)sample;
    }
  }
  if (text_pos > 0U && !fn_storage_write_exact(output, text_buffer, text_pos)) goto cleanup;
  ok = frame_index > 0U;

cleanup:
  if (input != NULL && pal_storage_close(&input) != STAT_OK) ok = false;
  if (output != NULL && pal_storage_close(&output) != STAT_OK) ok = false;
  return ok;
}

sta bool fn_storage_generate_outputs(void) {
  uedp_itnlog_log(pal_sys_get_tick(), ITNLOG_LEVEL_INFO, ITNLOG_TAG_PAL,
                  "[STORE] Generating WAV and raw CSV.");
  if (!fn_generate_wav_file() || !fn_generate_sample_csv()) return false;
  uedp_itnlog_log(pal_sys_get_tick(), ITNLOG_LEVEL_INFO, ITNLOG_TAG_PAL,
                  "[STORE] Generating FFT CSV and MFCC TXT.");
  return fn_generate_fft_csv() && fn_generate_mfcc_txt();
}

//ANCHOR - Biến debug số lượng các tác vụ đã được khởi tạo
ui32 system_action_count = 0x0u;

//ANCHOR - Khai báo message queue cho các task
uedp_msg_t* tnorm_usr_msgq[UEDP_TASK_MSG_QUEUE_SIZE];
uedp_msg_t* tnorm_acq_msgq[UEDP_TASK_MSG_QUEUE_SIZE];
uedp_msg_t* tnorm_dsp_msgq[UEDP_TASK_MSG_QUEUE_SIZE];
uedp_msg_t* tnorm_ai2_msgq[UEDP_TASK_MSG_QUEUE_SIZE];
uedp_msg_t* tnorm_spv_msgq[UEDP_TASK_MSG_QUEUE_SIZE];

//ANCHOR - Khai báo các biến toàn cục GDA
//NOTE - Sample `int x = 1;` or `char str[20] = "Hello";` or `float f = 3.14;`
sta vol ui32 gdp_ring_head = 0;
sta vol ui32 gdp_ring_tail = 0;
sta vol ui8 gdp_ring_overflow = 0;
sta vol ui8 gdp_warmup_left = 0;
sta vol i32 gdp_max_sample_value = 0;
sta i32 gdp_holdback_value = 0;
sta i64 gdp_filter_q8_value = 0;

//ANCHOR - Khai báo bảng task norm
task_norm_t app_task_table[] = {
  { TASK_NORM_USR, UEDP_TASK_PRI_LEVEL_8, UEDP_TASK_PRI_LEVEL_8, false, NULL, NULL, tnorm_usr_nhler, {0}, tnorm_usr_msgq },
  { TASK_NORM_ACQ, UEDP_TASK_PRI_LEVEL_7, UEDP_TASK_PRI_LEVEL_7, false, &fsm_tnorm_acq, NULL, tnorm_acq_nhler, {0}, tnorm_acq_msgq },
  { TASK_NORM_DSP, UEDP_TASK_PRI_LEVEL_9, UEDP_TASK_PRI_LEVEL_9, false, NULL, NULL, tnorm_dsp_nhler, {0}, tnorm_dsp_msgq },
  { TASK_NORM_AI2, UEDP_TASK_PRI_LEVEL_5, UEDP_TASK_PRI_LEVEL_5, false, NULL, NULL, tnorm_ai2_nhler, {0}, tnorm_ai2_msgq },
  { TASK_NORM_SPV, UEDP_TASK_PRI_LEVEL_4, UEDP_TASK_PRI_LEVEL_4, false, NULL, &tsm_task_spv, tnorm_spv_nhler, {0}, tnorm_spv_msgq },
  { UEDP_TASK_NORM_EOT_ID, UEDP_TASK_PRI_LEVEL_0, UEDP_TASK_PRI_LEVEL_0, false, NULL, NULL, NULL, {0}, NULL }
};

//ANCHOR - Khai báo bảng task poll
task_poll_t app_poll_table[] = {
  { TASK_POLL_LED, true, tpoll_led_phler },
  { UEDP_TASK_POLL_EOT_ID, false, NULL }
};


void tnorm_usr_nhler(uedp_msg_t* msg) {
  if (msg->sig == SIG_USR_START) {
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_TSK, "[USR] Session started.\n"
    );

    // NOTE - send message to TASK_NORM_ACQ to start acquisition
    uedp_msg_t* acq_msg = uedp_msg_alloc(TASK_NORM_ACQ, SIG_USR_START, 0u);
    if (acq_msg)
      uedp_task_norm_post_msg(TASK_NORM_ACQ, acq_msg);   

  }
  if (msg->sig == SIG_USR_STOP) {
    uedp_itnlog_log(
      pal_sys_get_tick(),ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_TSK, "[USR] Session ended. System enter while loop.\n"
    );

  }
  system_action_count++;
}

void fsm_tnorm_acq_state_trigger_onst(uedp_msg_t* msg);

void fsm_tnorm_acq_state_warmup_onst(uedp_msg_t* msg);

void fsm_tnorm_acq_state_streaming_onst(uedp_msg_t* msg);

void fsm_tnorm_acq_state_idle_onst(uedp_msg_t* msg);

//ANCHOR - Khai báo fsm_object
uedp_fsm_t fsm_tnorm_acq;

void tnorm_acq_nhler(uedp_msg_t* msg) {
  uedp_fsm_dispatch(&fsm_tnorm_acq, msg);
  system_action_count++;
}

void fsm_tnorm_acq_state_trigger_onst(uedp_msg_t* msg) {
  system_action_count++;
  if (msg->sig == UEDP_FSM_SIG_INIT) {
  
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] FSM initialized.\n"
    );

  }
  if (msg->sig == UEDP_FSM_SIG_EXIT) {
  
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Exit state trigger.\n"
    );

  }
  if (msg->sig == SIG_USR_START) {
  
    gdp_warmup_left = 25U;
    gdp_filter_q8_value = 0;
    gdp_holdback_value = 0;
    gdp_max_sample_value = 0;
    gdp_sample_count = 0U;
    callback_prev_raw16 = 0;
    audio_queue_head = 0U;
    audio_queue_tail = 0U;
    record_ring_head = 0U;
    record_ring_tail = 0U;
    record_capture_stopped = 0U;
    record_export_complete = 0U;
    record_start_pending = 1U;
    gdp_acq_error = 0U;
  }
  if (msg->sig == SIG_STORAGE_READY) {
    if (fn_platform_i2s_start(i2s_buffer, I2S_DMA_SAMPLES) != STAT_OK) {
      fn_fatal("I2S RX start failed");
      return;
    }
    if (uedp_timer_set(TASK_NORM_ACQ, SIG_TIMER_TRIGGER,
                       fn_platform_capture_timeout_ms(), UEDP_TIMER_ONE_SHOT) != STAT_OK) {
      fn_fatal("Acquisition timer setup failed");
      return;
    }
    uedp_fsm_go_next(&fsm_tnorm_acq, fsm_tnorm_acq_state_warmup_onst);
  }
}

void fsm_tnorm_acq_state_warmup_onst(uedp_msg_t* msg) {
  system_action_count++;
  if (msg->sig == UEDP_FSM_SIG_ENTRY) {
  
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Warmup state entry.\n"
    );

  }
  if (msg->sig == UEDP_FSM_SIG_EXIT) {
  
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Warmup state exit.\n"
    );

  }
  if (msg->sig == SIG_DMA_ERROR) {
    fn_fatal("I2S RX DMA error");
  }
  if (msg->sig == SIG_DMA_CALL) {
    const i16* audio_block = fn_i2s_get_pending_block();
    if (audio_block == NULL) {
      return;
    }
    if (gdp_warmup_left > 20U) {
      gdp_warmup_left--;
      fn_i2s_release_pending_block();
      return; // Bo qua ~80ms dau luc INMP441 moi thuc day
    }

    for (ui32 i = 0u; i < I2S_AUDIO_BLOCK_SAMPLES; ++i) {
      i32 raw16 = audio_block[i];
      // NOTE - Loc khu DC Offset online (~10Hz HPF)
      gdp_filter_q8_value += (((int64_t)raw16 << 8) - gdp_filter_q8_value) >> 9;
    }

    gdp_warmup_left--;
    fn_i2s_release_pending_block();
    if (gdp_warmup_left == 0u) {
      uedp_itnlog_log(
        pal_sys_get_tick(), ITNLOG_LEVEL_DEBUG,
        ITNLOG_TAG_FSM, "[ACQ] Warmup completed.\n"
      );
      uedp_fsm_go_next(&fsm_tnorm_acq, fsm_tnorm_acq_state_streaming_onst);
    }

  }
}

void fsm_tnorm_acq_state_streaming_onst(uedp_msg_t* msg) {
  system_action_count++;
  if (msg->sig == UEDP_FSM_SIG_ENTRY) {
  
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Streaming state entry.\n"
    );

  }
  if (msg->sig == UEDP_FSM_SIG_EXIT) {
  
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Streaming state exit.\n"
    );

  }
  if (msg->sig == SIG_DMA_ERROR) {
    fn_fatal("I2S RX DMA error");
  }
  if (msg->sig == SIG_DMA_CALL) {
    const i16* audio_block = fn_i2s_get_pending_block();
    if (audio_block == NULL) {
      return;
    }
    // NOTE - Move previous half buffer to the first half of dsp_buffer, then fill the second half with new samples from i2s_buffer
    memmove(&dsp_buffer[0], &dsp_buffer[512], 512 * sizeof(i16));

    ui32 out_index = 512;
    ui32 block_peak = 0U;

    for (ui32 i = 0U; i < I2S_AUDIO_BLOCK_SAMPLES; ++i) {
      i32 raw16 = audio_block[i];
      // NOTE - Loc khu DC Offset online (~10Hz HPF)
      gdp_filter_q8_value += (((int64_t)raw16 << 8) - gdp_filter_q8_value) >> 9;
      i32 clean16 = raw16 - (i32)(gdp_filter_q8_value >> 8);

      // NOTE - Clamp the clean16 value to fit into i16 range
      if (clean16 > 32767)  clean16 = 32767;
      if (clean16 < -32768) clean16 = -32768;

      // NOTE - Store the clean16 value into dsp_buffer
      dsp_buffer[out_index++] = (i16)clean16;

      if (gdp_sample_count < RECORDING_SAMPLES) {
        ui32 next_head = (record_ring_head + 1U) & (RECORD_RING_SAMPLES - 1U);
        if (next_head == record_ring_tail) {
          fn_fatal("Capture storage ring overflow");
          return;
        }
        record_ring[record_ring_head] = (i16)clean16;
        APP_MEMORY_BARRIER();
        record_ring_head = next_head;
        gdp_sample_count++;
      }

      // Peak is accumulated for the recording and separately measured per block.
      i32 mag = (clean16 < 0) ? -clean16 : clean16;
      if (mag > block_peak) block_peak = (ui32)mag;
      if (mag > gdp_capture_peak) gdp_capture_peak = mag;
    }
    fn_i2s_release_pending_block();
    gdp_max_sample_value = (i32)block_peak;

    uedp_msg_t* dsp_msg = uedp_msg_alloc(TASK_NORM_DSP, SIG_FRAME_READY, sizeof(void*));
    if (dsp_msg) {
      uedp_msg_set_data_ref(dsp_msg, dsp_buffer); // ptype: REF (truyền địa chỉ dsp_buffer toàn cục)
      uedp_task_norm_post_msg(TASK_NORM_DSP, dsp_msg);
    }

    if (block_peak > 28000U) { // NOTE - Threshold for anomaly detection
      uedp_itnlog_log(
        pal_sys_get_tick(), ITNLOG_LEVEL_WARN,
        ITNLOG_TAG_FSM, "[ACQ] Anomaly detected!"
      );

      // NOTE - Send anomaly detected signal to TASK_NORM_SPV for further action
      uedp_msg_t* spv_msg = uedp_msg_alloc(TASK_NORM_SPV, SIG_THRESHHOLD_TRIGGER, sizeof(ui32));
      if (spv_msg) {
        uedp_msg_set_data_val(spv_msg, block_peak, ui32);
        uedp_task_norm_post_msg(TASK_NORM_SPV, spv_msg);
      }
    }
    gdp_max_sample_value = 0; // Reset per-block peak even when below threshold.

  }
  if (msg->sig == SIG_TIMER_TRIGGER) {
  
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Acquisition time limit reached. Stopping acquisition.\n"
    );
    if (fn_platform_i2s_stop() != STAT_OK) {
      fn_fatal("I2S RX stop failed");
      return;
    }
    record_capture_stopped = 1U;

    uedp_fsm_go_next(&fsm_tnorm_acq, fsm_tnorm_acq_state_idle_onst);
  }
}

void fsm_tnorm_acq_state_idle_onst(uedp_msg_t* msg) {
  system_action_count++;
  if (msg->sig == UEDP_FSM_SIG_ENTRY) {
  
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Idle state entry. Acquisition stopped.\n"
    );

  }
}

void tnorm_dsp_nhler(uedp_msg_t* msg) {
  if (msg->sig == SIG_USR_START) {
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_TSK, "[DSP] Frame ready for FFT processing.\n"
    );

    // NOTE - memory alignment with sta allocation for FFT processing
    if (fft_cfg == NULL) {
      fft_cfg = kiss_fftr_alloc((int)FFT_SIZE, 0, fft_work_mem, &fft_work_mem_size);
      if (fft_cfg == NULL) {
        fn_fatal("KissFFT initialization failed");
        return;
      }
    }
    memset(gda_avg_mag, 0, sizeof(gda_avg_mag));
    gda_fft_frame_count = 0U;

    const float two_pi = 6.28318530718f;
    for (ui32 i = 0U; i < FFT_SIZE; ++i) {
      hann_win[i] = 0.5f * (1.0f - cosf(two_pi * (float)i / (float)(FFT_SIZE - 1U)));
    }

    mfcc_default_config(&mfcc_cfg);
    mfcc_cfg.fs_hz       = 32000U;
    mfcc_cfg.n_fft       = 1024U;
    mfcc_cfg.hop         = 512U;   // 50% Overlap
    mfcc_cfg.n_mels      = 40U;
    mfcc_cfg.n_mfcc      = 13U;
    mfcc_cfg.fmin_hz     = 100.0f;
    mfcc_cfg.fmax_hz     = 7000.0f;
    mfcc_cfg.input_scale = 1.0f / 32768.0f; // Chuẩn hóa về [-1.0, 1.0]
    mfcc_cfg.dc_removal  = 1U;

    size_t needed_ws = mfcc_workspace_size(&mfcc_cfg);
    if ((needed_ws == 0U) || (needed_ws > sizeof(mfcc_ws))) {
      fn_fatal("MFCC workspace configuration invalid");
      return;
    }
    if (mfcc_init(&mfcc_ctx, &mfcc_cfg, mfcc_ws, sizeof(mfcc_ws)) != MFCC_OK) {
      fn_fatal("MFCC initialization failed");
      return;
    }

  }
  if (msg->sig == SIG_FRAME_READY) {
    i16* frame_data = *(i16**)msg->data;
    if (frame_data == NULL || fft_cfg == NULL) {
      fn_fatal("DSP received an invalid frame or is not initialized");
      return;
    }

    for (ui32 i = 0U; i < FFT_SIZE; ++i) {
      frame_f32[i] = (float)frame_data[i];
      fft_in[i] = (float)frame_data[i] * hann_win[i];
    }

    kiss_fftr(fft_cfg, fft_in, fft_out);
    const float scale_ac = 4.0f / (float)FFT_SIZE;
    const float scale_dc = 2.0f / (float)FFT_SIZE;
    float high_band_energy = 0.0f;

    for (ui32 k = 0U; k < FFT_BINS; ++k) {
      float re = fft_out[k].r;
      float im = fft_out[k].i;
      float mag = sqrtf(re * re + im * im);
      float amp = mag * ((k == 0U || k == (FFT_BINS - 1U)) ? scale_dc : scale_ac);

      gda_avg_mag[k] += amp;

      // Tích lũy năng lượng dải tần số cao (2kHz - 8kHz) để bắt lỗi ổ bi
      // Bin k tương ứng với: freq = k * 32000 / 1024 = k * 31.25 Hz
      if (k >= 64 && k <= 256)
        high_band_energy += amp;
    }

    if (high_band_energy > 50000.0f) {
      uedp_msg_t* abn_msg = uedp_msg_alloc(TASK_NORM_SPV, SIG_DATA_ABNOMALLY, sizeof(float));
      if (abn_msg) {
        uedp_msg_set_data_val(abn_msg, high_band_energy, float);
        uedp_task_norm_post_msg(TASK_NORM_SPV, abn_msg);
      }
    }

    if (mfcc_compute_frame(&mfcc_ctx, frame_f32, gda_mfcc_out) != MFCC_OK) {
      fn_fatal("MFCC frame computation failed");
      return;
    }
    gda_fft_frame_count++;

    uedp_msg_t* mfcc_msg = uedp_msg_alloc(TASK_NORM_AI2, SIG_FEATURE_READY, sizeof(void*));
    if (mfcc_msg) {
      uedp_msg_set_data_ref(mfcc_msg, gda_mfcc_out); // ptype: REF (truyền địa chỉ gda_mfcc_out toàn cục)
      uedp_task_norm_post_msg(TASK_NORM_AI2, mfcc_msg);
    }

  }
  system_action_count++;
}

void tnorm_ai2_nhler(uedp_msg_t* msg) {
  if (msg->sig == SIG_FEATURE_READY) {
    // Nạp 13 hệ số MFCC vào Tensor Arena và invoke TFLite Micro
    // Giả lập tính toán: nếu biên độ rung động cao -> sinh Anomaly Score
    int anomaly_score = (gdp_capture_peak > 25000) ? 92 : 12;

    // Gửi kết quả chẩn đoán về cho Task Giám sát (SPV)
    uedp_msg_t* m = uedp_msg_alloc(TASK_NORM_SPV, SIG_DIAG_RESULT, sizeof(int));
    if (m) {
      uedp_msg_set_data_val(m, anomaly_score, int);
      uedp_task_norm_post_msg(TASK_NORM_SPV, m);
    }

  }
  system_action_count++;
}
//ANCHOR - Khai báo value tsm_spv_state_healthy_ID
#define tsm_spv_state_healthy_ID (UEDP_TSM_STATE_MIN + UEDP_TSM_STATE_OFFSET + 0u)

//ANCHOR - Khai báo các hàm entry, active, exit cho state tsm_spv_state_healthy_ID
void tsm_spv_state_healthy_ntry(uedp_msg_t* msg);
void tsm_spv_state_healthy_onst(uedp_msg_t* msg);
void tsm_spv_state_healthy_exit(uedp_msg_t* msg);

//ANCHOR - Khai báo value tsm_spv_state_alarm_ID
#define tsm_spv_state_alarm_ID (UEDP_TSM_STATE_MIN + UEDP_TSM_STATE_OFFSET + 1u)

//ANCHOR - Khai báo các hàm entry, active, exit cho state tsm_spv_state_alarm_ID
void tsm_spv_state_alarm_ntry(uedp_msg_t* msg);
void tsm_spv_state_alarm_onst(uedp_msg_t* msg);
void tsm_spv_state_alarm_exit(uedp_msg_t* msg);

//ANCHOR - Khai báo value và handler cho trạng thái Warning của SPV
#define tsm_spv_state_warning_ID (UEDP_TSM_STATE_MIN + UEDP_TSM_STATE_OFFSET + 2u)
void tsm_spv_state_warning_ntry(uedp_msg_t* msg);
void tsm_spv_state_warning_onst(uedp_msg_t* msg);
void tsm_spv_state_warning_exit(uedp_msg_t* msg);

//ANCHOR - Khai báo tsm_object
uedp_tsm_t tsm_task_spv;

tsm_trans_t tsm_spv_state_healthy_trans[] = {
  { SIG_DIAG_RESULT, (tsm_spv_state_alarm_ID), tsm_spv_state_healthy_onst },
  { SIG_THRESHHOLD_TRIGGER, (tsm_spv_state_warning_ID), tsm_spv_state_healthy_onst },
  { SIG_DATA_ABNOMALLY, (tsm_spv_state_warning_ID), tsm_spv_state_healthy_onst },
};

tsm_trans_t tsm_spv_state_alarm_trans[] = {
  { SIG_DIAG_RESULT, UEDP_TSM_STATE_STAY, tsm_spv_state_alarm_onst },
  { SIG_THRESHHOLD_TRIGGER, UEDP_TSM_STATE_STAY, tsm_spv_state_alarm_onst },
  { SIG_DATA_ABNOMALLY, UEDP_TSM_STATE_STAY, tsm_spv_state_alarm_onst },
  { SIG_USR_STOP, (tsm_spv_state_healthy_ID), tsm_spv_state_alarm_onst },
};

tsm_trans_t tsm_spv_state_warning_trans[] = {
  { SIG_DIAG_RESULT, (tsm_spv_state_alarm_ID), tsm_spv_state_warning_onst },
  { SIG_THRESHHOLD_TRIGGER, UEDP_TSM_STATE_STAY, tsm_spv_state_warning_onst },
  { SIG_DATA_ABNOMALLY, UEDP_TSM_STATE_STAY, tsm_spv_state_warning_onst },
  { SIG_USR_STOP, (tsm_spv_state_healthy_ID), tsm_spv_state_warning_onst },
};

tsm_state_desc_t tsm_task_spv_tbl[] = {
  { tsm_spv_state_healthy_ID, tsm_spv_state_healthy_ntry, tsm_spv_state_healthy_exit, tsm_spv_state_healthy_trans, (ui8)(sizeof(tsm_spv_state_healthy_trans) / sizeof(tsm_spv_state_healthy_trans[0])) },
  { tsm_spv_state_alarm_ID, tsm_spv_state_alarm_ntry, tsm_spv_state_alarm_exit, tsm_spv_state_alarm_trans, (ui8)(sizeof(tsm_spv_state_alarm_trans) / sizeof(tsm_spv_state_alarm_trans[0])) },
  { tsm_spv_state_warning_ID, tsm_spv_state_warning_ntry, tsm_spv_state_warning_exit, tsm_spv_state_warning_trans, (ui8)(sizeof(tsm_spv_state_warning_trans) / sizeof(tsm_spv_state_warning_trans[0])) },
};

void tnorm_spv_nhler(uedp_msg_t* msg) {
  uedp_tsm_dispatch(&tsm_task_spv, msg);
  system_action_count++;
}

void tsm_spv_state_healthy_ntry(uedp_msg_t* msg) {
  system_action_count++;

  uedp_itnlog_log(
    pal_sys_get_tick(), ITNLOG_LEVEL_INFO,
    ITNLOG_TAG_FSM, "[SPV] Healthy state entered.\n"
  );

}

void tsm_spv_state_healthy_onst(uedp_msg_t* msg) {
  system_action_count++;

  if (msg->sig == SIG_DIAG_RESULT) {
    int anomaly_score = *(int*)msg->data;
    (void)anomaly_score;
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_INFO,
      ITNLOG_TAG_FSM, "[SPV] Anomaly score received."
    );
  } else if (msg->sig == SIG_THRESHHOLD_TRIGGER) {
    ui32 peak_value = *(ui32*)msg->data;
    (void)peak_value;
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_WARN,
      ITNLOG_TAG_FSM, "[SPV] Threshold trigger received."
    );
  } else if (msg->sig == SIG_DATA_ABNOMALLY) {
    float high_band_energy = *(float*)msg->data;
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_WARN,
      ITNLOG_TAG_FSM, "[SPV] High band energy anomaly detected."
    );
    (void)high_band_energy;
  }

}

void tsm_spv_state_healthy_exit(uedp_msg_t* msg) {
  system_action_count++;

  uedp_itnlog_log(
    pal_sys_get_tick(), ITNLOG_LEVEL_INFO,
    ITNLOG_TAG_FSM, "[SPV] Healthy state exited.\n"
  );

}

void tsm_spv_state_alarm_ntry(uedp_msg_t* msg) {
  system_action_count++;

  // FIXME - current output from AI2 is unknown due to not implemented yet, so we just place a commnet here

}

void tsm_spv_state_alarm_onst(uedp_msg_t* msg) {
  system_action_count++;

  uedp_itnlog_log(
    pal_sys_get_tick(), ITNLOG_LEVEL_WARN,
    ITNLOG_TAG_FSM, "[SPV] Alarm state entered. Anomaly detected!\n"
  );

}

void tsm_spv_state_alarm_exit(uedp_msg_t* msg) {
  system_action_count++;

  uedp_itnlog_log(
    pal_sys_get_tick(), ITNLOG_LEVEL_WARN,
    ITNLOG_TAG_FSM, "[SPV] Alarm state exited.\n"
  );

}

void tsm_spv_state_warning_ntry(uedp_msg_t* msg) {
  (void)msg;
  system_action_count++;
  uedp_itnlog_log(
    pal_sys_get_tick(), ITNLOG_LEVEL_WARN,
    ITNLOG_TAG_TSM, "[SPV] Warning state entered: threshold/spectral anomaly."
  );
}

void tsm_spv_state_warning_onst(uedp_msg_t* msg) {
  system_action_count++;
  if (msg->sig == SIG_THRESHHOLD_TRIGGER) {
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_WARN,
      ITNLOG_TAG_TSM, "[SPV] Threshold anomaly persists in Warning state."
    );
  } else if (msg->sig == SIG_DATA_ABNOMALLY) {
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_WARN,
      ITNLOG_TAG_TSM, "[SPV] High-band spectral anomaly persists in Warning state."
    );
  } else if (msg->sig == SIG_DIAG_RESULT) {
    uedp_itnlog_log(
      pal_sys_get_tick(), ITNLOG_LEVEL_WARN,
      ITNLOG_TAG_TSM, "[SPV] AI diagnosis escalated Warning to Alarm."
    );
  }
}

void tsm_spv_state_warning_exit(uedp_msg_t* msg) {
  (void)msg;
  system_action_count++;
  uedp_itnlog_log(
    pal_sys_get_tick(), ITNLOG_LEVEL_INFO,
    ITNLOG_TAG_TSM, "[SPV] Warning state exited."
  );
}

void logic_init(void) {
  ocesvc_ctrl_init();
  ocesvc_register(&storage_ocesvc);
  ocesvc_register(&itnlog_ocesvc);
  uedp_task_norm_create(app_task_table);
  for (ui8 task_index = 0U; app_task_table[task_index].id != UEDP_TASK_NORM_EOT_ID; ++task_index) {
    app_task_table[task_index].cur_pri = app_task_table[task_index].base_pri;
  }
  uedp_task_poll_create(app_poll_table);
  uedp_tsm_init(&tsm_task_spv, tsm_task_spv_tbl, (ui8)3, tsm_spv_state_healthy_ID, NULL);
  uedp_fsm_init(&fsm_tnorm_acq, fsm_tnorm_acq_state_trigger_onst);
  fn_platform_i2s_set_callback(fn_i2s_rx_callback);

  uedp_msg_t* dsp_init_msg = uedp_msg_alloc(TASK_NORM_DSP, SIG_USR_START, 0u);
  if (dsp_init_msg != NULL) {
    (void)uedp_task_norm_post_msg(TASK_NORM_DSP, dsp_init_msg);
  }

  uedp_msg_t* start_msg = uedp_msg_alloc(TASK_NORM_USR, SIG_USR_START, 0u);
  if (start_msg) {
    (void)uedp_task_norm_post_msg(TASK_NORM_USR, start_msg);
  }
}

void tpoll_led_phler(void) {
  system_action_count++;
  fn_platform_led_set(true);
}

void oce_sd_incident_dump_handler(void) {
  /* OUTEXEC OCE_SD_INCIDENT_DUMP, context: NULL, state: READY. */
}

int app_main(void) {
  uedp_core_init();
  logic_init();
  while (1) {
    if (gdp_acq_error != 0U) {
      (void)fn_platform_i2s_stop();
      if (record_storage_mounted != 0U || record_file_open != 0U) {
        (void)ocesvc_set_ready(&storage_ocesvc);
        while (record_storage_mounted != 0U || record_file_open != 0U) {
          ocesvc_scheduler();
        }
      }
      UEDP_PANIC(app_fatal_reason);
      while (1) {
      }
    }
    RETR_STAT scheduler_status = uedp_task_scheduler();
    if (scheduler_status == STAT_NRDY) {
      if (uedp_itnlog_get_log_count() > 0U) {
        (void)ocesvc_set_ready(&itnlog_ocesvc);
      }
      if (fn_storage_work_pending()) {
        (void)ocesvc_set_ready(&storage_ocesvc);
      }
      ocesvc_scheduler();
    }
#if APP_PLATFORM_SIMULATION
    if (specific_simulation_complete() && record_export_complete != 0U &&
        uedp_itnlog_get_log_count() == 0U && scheduler_status == STAT_NRDY) {
      specific_mock_stats_t stats = {0};
      specific_get_mock_stats(&stats);
      bool passed = (stats.dma_half_callbacks >= 27U) &&
                    (gda_fft_frame_count > 0U) &&
                    (gdp_capture_peak > 0);
      printf("\n[MOCK] callbacks=%lu frames=%lu peak=%ld tone=%luHz amplitude=%lu\n",
             (unsigned long)stats.dma_half_callbacks,
             (unsigned long)gda_fft_frame_count,
             (long)gdp_capture_peak,
             (unsigned long)stats.configured_frequency_hz,
             (unsigned long)stats.configured_amplitude);
      printf("[MOCK] simulation %s\n", passed ? "PASS" : "FAIL");
      specific_cleanup();
      return passed ? 0 : 1;
    }
    if (scheduler_status == STAT_NRDY) {
      specific_idle_wait();
    }
#endif
  }
  return 0;
}
