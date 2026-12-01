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
#define I2S_DMA_HALF_WORDS           (I2S_DMA_SAMPLES / 2U)
#define I2S_DMA_HALF_SAMPLE_LENGTH   I2S_DMA_HALF_WORDS
#define I2S_AUDIO_BLOCK_SAMPLES      (I2S_DMA_HALF_WORDS / 2U)
#define I2S_AUDIO_QUEUE_BLOCKS       8U
#define FFT_SIZE                     1024U
#define FFT_BINS                     ((FFT_SIZE / 2U) + 1U)
#define MFCC_WS_BYTES                (104U * 1024U)

sta vol ui8 gdp_acq_error;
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
sta vol ui32 gdp_sample_count = 0;
sta vol ui8 gdp_warmup_left = 0;
sta vol i32 gdp_max_sample_value = 0;
sta vol ui8 gdp_acq_error = 0;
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

    (void)uedp_timer_set(TASK_NORM_ACQ, SIG_TIMER_TRIGGER,
               fn_platform_capture_timeout_ms(), UEDP_TIMER_ONE_SHOT);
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
    callback_prev_raw16 = 0;
    audio_queue_head = 0U;
    audio_queue_tail = 0U;
    gdp_acq_error = 0U;
    if (fn_platform_i2s_start(i2s_buffer, I2S_DMA_SAMPLES) != STAT_OK) {
      fn_fatal("I2S RX start failed");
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

      // NOTE - max peak detection
      i32 mag = (clean16 < 0) ? -clean16 : clean16;
      if (mag > gdp_max_sample_value)
        gdp_max_sample_value = mag;
    }
    fn_i2s_release_pending_block();
    gdp_capture_peak = gdp_max_sample_value;

    uedp_msg_t* dsp_msg = uedp_msg_alloc(TASK_NORM_DSP, SIG_FRAME_READY, sizeof(void*));
    if (dsp_msg) {
      uedp_msg_set_data_ref(dsp_msg, dsp_buffer); // ptype: REF (truyền địa chỉ dsp_buffer toàn cục)
      uedp_task_norm_post_msg(TASK_NORM_DSP, dsp_msg);
    }

    if (gdp_max_sample_value > 28000) { // NOTE - Threshold for anomaly detection
      uedp_itnlog_log(
        pal_sys_get_tick(), ITNLOG_LEVEL_WARN,
        ITNLOG_TAG_FSM, "[ACQ] Anomaly detected!"
      );

      // NOTE - Send anomaly detected signal to TASK_NORM_SPV for further action
      uedp_msg_t* spv_msg = uedp_msg_alloc(TASK_NORM_SPV, SIG_THRESHHOLD_TRIGGER, sizeof(ui32));
      if (spv_msg) {
        uedp_msg_set_data_val(spv_msg, (ui32)gdp_max_sample_value, ui32);
        uedp_task_norm_post_msg(TASK_NORM_SPV, spv_msg);
      }

      gdp_max_sample_value = 0; // Reset max sample value after sending the signal
    }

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
      UEDP_PANIC(app_fatal_reason);
      while (1) {
      }
    }
    RETR_STAT scheduler_status = uedp_task_scheduler();
    uedp_itnlog_dump();
#if APP_PLATFORM_SIMULATION
    if (specific_simulation_complete() && scheduler_status == STAT_NRDY) {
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
