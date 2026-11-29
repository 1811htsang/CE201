//ANCHOR - Khai báo thư viện chuẩn
#include <stdint.h>

//ANCHOR - Khai báo thư viện uEDP
#include "uedp_core.h"
#include "uedp_fcr.h"
#include "uedp_fsm.h"
#include "uedp_itnlog.h"
#include "uedp_msg.h"
#include "uedp_ocesvc.h"
#include "uedp_task.h"
#include "uedp_timer.h"
#include "uedp_fsm.h"

//ANCHOR - Khai báo thư viện hệ thống
#include "pal_logdp.h"
#include "pal_memrp.h"
#include "pal_rprintf.h"

//ANCHOR - Khai báo thư viện app
#include "app_cfg.h"
#include "app_decl.h"

//ANCHOR - Biến debug số lượng các tác vụ đã được khởi tạo
uint32_t system_action_count = 0x0u;

//ANCHOR - Khai báo message queue cho các task
uedp_msg_t* tnorm_usr_msgq[UEDP_MSG_BLANK_QUEUE_SIZE];
uedp_msg_t* tnorm_acq_msgq[UEDP_MSG_BLANK_QUEUE_SIZE];
uedp_msg_t* tnorm_dsp_msgq[UEDP_MSG_BLANK_QUEUE_SIZE];
uedp_msg_t* tnorm_ai2_msgq[UEDP_MSG_BLANK_QUEUE_SIZE];
uedp_msg_t* tnorm_spv_msgq[UEDP_MSG_BLANK_QUEUE_SIZE];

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
  { TASK_NORM_DSP, UEDP_TASK_PRI_LEVEL_6, UEDP_TASK_PRI_LEVEL_6, false, NULL, NULL, tnorm_dsp_nhler, {0}, tnorm_dsp_msgq },
  { TASK_NORM_AI2, UEDP_TASK_PRI_LEVEL_5, UEDP_TASK_PRI_LEVEL_5, false, NULL, NULL, tnorm_ai2_nhler, {0}, tnorm_ai2_msgq },
  { TASK_NORM_SPV, UEDP_TASK_PRI_LEVEL_4, UEDP_TASK_PRI_LEVEL_4, false, NULL, &tsm_task_spv, tnorm_spv_nhler, {0}, tnorm_spv_msgq },
  { UEDP_TASK_NORM_EOT_ID, UEDP_TASK_PRI_LEVEL_0, UEDP_TASK_PRI_LEVEL_0, false, NULL, NULL, NULL, {0}, NULL }
};

//ANCHOR - Khai báo bảng task poll
task_poll_t app_poll_table[] = {
  { TASK_POLL_LED, false, tpoll_led_phler },
  { UEDP_TASK_POLL_EOT_ID, false, NULL }
};


void tnorm_usr_nhler(uedp_msg_t* msg) {
  if (msg->sig == SIG_USR_START) {
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_TSK, "[USR] Session started.\n"
    );

    uedp_timer_set(TASK_NORM_ACQ, SIG_TIMER_TRIGGER, 10500, UEDP_TIMER_ONE_SHOT);      
    // NOTE - send message to TASK_NORM_ACQ to start acquisition
    uedp_msg_t* acq_msg = uedp_msg_alloc(TASK_NORM_ACQ, SIG_USR_START, 0u);
    if (acq_msg)
      uedp_task_norm_post_msg(TASK_NORM_ACQ, acq_msg);   

  }
  if (msg->sig == SIG_USR_STOP) {
    uedp_itnlog_log(
      HAL_GetTick(),ITNLOG_LEVEL_DEBUG,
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
      HAL_GetTick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] FSM initialized.\n"
    );

  }
  if (msg->sig == UEDP_FSM_SIG_EXIT) {
  
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Exit state trigger.\n"
    );

  }
  if (msg->sig == SIG_USR_START) {
  
    if (HAL_I2S_Receive_DMA(&hi2s1, (ui16 *)i2s_buffer, I2S_DMA_SAMPLES) != HAL_OK)
      Error_Handler();

    uedp_fsm_go_next(&fsm_tnorm_acq, fsm_tnorm_acq_state_warmup_onst);
  }
}

void fsm_tnorm_acq_state_warmup_onst(uedp_msg_t* msg) {
  system_action_count++;
  if (msg->sig == UEDP_FSM_SIG_ENTRY) {
  
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Warmup state entry.\n"
    );

    // NOTE - Start timer with 400ms timeout to ensure the warmup process is completed before update timer to 10s.
    if (uedp_timer_set(TASK_NORM_ACQ, SIG_WARMUP_TIMEOUT, 400, UEDP_TIMER_MODE_ONESHOT) != UEDP_OK) {
      Error_Handler();
    }

  }
  if (msg->sig == UEDP_FSM_SIG_EXIT) {
  
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Warmup state exit.\n"
    );

  }
  if (msg->sig == SIG_DMA_CALL) {
  
    if (gdp_warmup_left > 20U) {
      gdp_warmup_left--;
      return; // Bo qua ~80ms dau luc INMP441 moi thuc day
    }

    for (ui32 i = 0u; i < GLB_I2S_DMA_HALF_SAMPLE_LENGTH; i += 2u) {
      int32_t sL = DecodeI2S24(i2s_buffer[i]) >> 8;
      int32_t sR = DecodeI2S24(i2s_buffer[i + 1u]) >> 8;

      // NOTE - Gop 2 kenh va xoa gai 1-mau khi L/R chuyen trang thai
      int32_t raw16;
      if ((sL == 0) && (sR == 0))
        raw16 = gdp_holdback_value;
      else {
        raw16 = (sL != 0) ? sL : sR;
        gdp_holdback_value = raw16;
      }

      // NOTE - Loc khu DC Offset online (~10Hz HPF)
      gdp_filter_q8_value += (((int64_t)raw16 << 8) - gdp_filter_q8_value) >> 9;
    }

    gdp_warmup_left--;
    if (gdp_warmup_left == 0u) {
      uedp_itnlog_log(
        HAL_GetTick(), ITNLOG_LEVEL_DEBUG,
        ITNLOG_TAG_FSM, "[ACQ] Warmup completed.\n"
      );
      uedp_fsm_go_next(&fsm_acq, fsm_tnorm_acq_state_streaming);
    }

  }
}

void fsm_tnorm_acq_state_streaming_onst(uedp_msg_t* msg) {
  system_action_count++;
  if (msg->sig == UEDP_FSM_SIG_ENTRY) {
  
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Streaming state entry.\n"
    );

  }
  if (msg->sig == UEDP_FSM_SIG_EXIT) {
  
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Streaming state exit.\n"
    );

  }
  if (msg->sig == SIG_DMA_CALL) {
  
    // NOTE - Move previous half buffer to the first half of dsp_buffer, then fill the second half with new samples from i2s_buffer
    memmove(&dsp_buffer[0], &dsp_buffer[512], 512 * sizeof(int16_t));

    ui32 out_index = 512;

    for (ui32 i = 0u; i < GLB_I2S_DMA_HALF_SAMPLE_LENGTH; i += 2u) {
      int32_t sL = DecodeI2S24(i2s_buffer[i]) >> 8;
      int32_t sR = DecodeI2S24(i2s_buffer[i + 1U]) >> 8;

      // NOTE - Gop 2 kenh va xoa gai 1-mau khi L/R chuyen trang thai
      int32_t raw16;
      if ((sL == 0) && (sR == 0))
        raw16 = gdp_holdback_value;
      else {
        raw16 = (sL != 0) ? sL : sR;
        gdp_holdback_value = raw16;
      }

      // NOTE - Loc khu DC Offset online (~10Hz HPF)
      gdp_filter_q8_value += (((int64_t)raw16 << 8) - gdp_filter_q8_value) >> 9;
      int32_t clean16 = raw16 - (int32_t)(gdp_filter_q8_value >> 8);

      // NOTE - Clamp the clean16 value to fit into int16_t range
      if (clean16 > 32767)  clean16 = 32767;
      if (clean16 < -32768) clean16 = -32768;

      // NOTE - Store the clean16 value into dsp_buffer
      dsp_buffer[out_index++] = (int16_t)clean16;

      // NOTE - max peak detection
      i32 mag = (clean16 < 0) ? -clean16 : clean16;
      if (mag > gdp_max_sample_value)
        gdp_max_sample_value = mag;
    }

    uedp_msg_t* dsp_msg = uedp_msg_alloc(TASK_NORM_DSP, SIG_FRAME_READY, sizeof(ui16));
    if (dsp_msg) {
      uedp_msg_set_data_ref(dsp_msg, dsp_buffer); // ptype: REF (truyền địa chỉ dsp_buffer toàn cục)
      uedp_task_norm_post_msg(TASK_NORM_DSP, dsp_msg);
    }

    if (gdp_max_sample_value > 28000) { // NOTE - Threshold for anomaly detection
      gdp_max_sample_value = gdp_max_sample_value;
      uedp_itnlog_log(
        HAL_GetTick(), ITNLOG_LEVEL_WARN,
        ITNLOG_TAG_FSM, "[ACQ] Anomaly detected!"
      );

      // NOTE - Send anomaly detected signal to TASK_NORM_SPV for further action
      uedp_msg_t* spv_msg = uedp_msg_alloc(TASK_NORM_SPV, SIG_THRESHHOLD_TRIGGER, sizeof(ui32));
      if (spv_msg) {
        uedp_msg_set_data_val(spv_msg, &gdp_max_sample_value, sizeof(ui32));
        uedp_task_norm_post_msg(TASK_NORM_SPV, spv_msg);
      }

      gdp_max_sample_value = 0; // Reset max sample value after sending the signal
    }

  }
  if (msg->sig == SIG_TIMER_TRIGGER) {
  
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Acquisition time limit reached. Stopping acquisition.\n"
    );
    HAL_I2S_DMAStop(&hi2s1);

    uedp_fsm_go_next(&fsm_tnorm_acq, fsm_tnorm_acq_state_idle_onst);
  }
}

void fsm_tnorm_acq_state_idle_onst(uedp_msg_t* msg) {
  system_action_count++;
  if (msg->sig == UEDP_FSM_SIG_ENTRY) {
  
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_FSM, "[ACQ] Idle state entry. Acquisition stopped.\n"
    );

  }
}

void tnorm_dsp_nhler(uedp_msg_t* msg) {
  if (msg->sig == SIG_USR_START) {
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_DEBUG,
      ITNLOG_TAG_TSK, "[DSP] Frame ready for FFT processing.\n"
    );

    // NOTE - memory alignment with static allocation for FFT processing
    if (cfg == NULL) {
      cfg = kiss_fftr_alloc(1024, 0, fft_work_mem, &mem_len);
      if (cfg == NULL) Error_Handler(); // FIXME - RAISE FCR
    }
    memset(gda_avg_mag, 0, sizeof(float) * 513);
    # CRITICAL - move into global scope extern float gda_avg_mag[513];, extern uint32_t gda_fft_frame_count;, gda_fft_frame_count = 0;, extern float gda_mfcc_out[13];

    for (uint32_t i = 0; i < 1024; ++i)
      hann_win[i] = 0.5f * (1.0f - cosf(two_pi * (float)i / 1023.0f));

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
    if ((needed_ws == 0) || (needed_ws > sizeof(mfcc_ws))) 
      Error_Handler();
    if (mfcc_init(&mfcc_ctx, &mfcc_cfg, mfcc_ws, sizeof(mfcc_ws)) != MFCC_OK)
      Error_Handler();

  }
  if (msg->sig == SIG_FRAME_READY) {
    int16_t* frame_data = (int16_t*)msg->data;

    for (uint32_t i = 0; i < 1024; ++i) {
      frame_f32[i] = (float)frame_data[i] * hann_win[i];
      fft_in[i] = frame_f32[i];
    }

    kiss_fftr(cfg, fft_in, fft_out);
    const float scale_ac = 4.0f / 1024.0f;
    const float scale_dc = 2.0f / 1024.0f;
    float high_band_energy = 0.0f;

    for (uint32_t k = 0; k < 513; ++k) {
      float re = fft_out[k].r;
      float im = fft_out[k].i;
      float mag = sqrtf(re * re + im * im);
      float amp = mag * ((k == 0 || k == 512) ? scale_dc : scale_ac);

      gda_avg_mag[k] += amp;

      // Tích lũy năng lượng dải tần số cao (2kHz - 8kHz) để bắt lỗi ổ bi
      // Bin k tương ứng với: freq = k * 32000 / 1024 = k * 31.25 Hz
      if (k >= 64 && k <= 256)
        high_band_energy += amp;
    }

    if (high_band_energy > 50000.0f) {
      uedp_msg_t* abn_msg = uedp_msg_alloc(TASK_NORM_SPV, SIG_DATA_ABNOMALLY, sizeof(float));
      if (abn_msg) {
        uedp_msg_set_data_val(abn_msg, &high_band_energy, sizeof(float));
        uedp_task_norm_post_msg(TASK_NORM_SPV, abn_msg);
      }
    }

    if (mfcc_compute_frame(&mfcc_ctx, frame_f32, gda_mfcc_out) != MFCC_OK)
      Error_Handler(); // CRITICAL - raise FCR, SPV only take into account the anomaly score, not the internal and PAL error
    gda_fft_frame_count++;

    uedp_msg_t* mfcc_msg = uedp_msg_alloc(TASK_NORM_AI2, SIG_FEATURES_READY, sizeof(ui8));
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
    int anomaly_score = (GDA_CAPTURE_PEAK > 25000) ? 92 : 12;

    // Gửi kết quả chẩn đoán về cho Task Giám sát (SPV)
    uedp_msg_t* m = uedp_msg_alloc(TASK_NORM_SPV, SIG_DIAG_RESULT, sizeof(int));
    if (m) {
      uedp_msg_set_data_val(m, &anomaly_score, sizeof(int));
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

//ANCHOR - Khai báo tsm_object
uedp_tsm_t tsm_task_spv;

tsm_trans_t tsm_spv_state_healthy_trans[] = {
  { SIG_DIAG_RESULT, (tsm_spv_state_alarm_ID), tsm_spv_state_healthy_onst },
  { SIG_WARMUP_TIMEOUT, (tsm_spv_state_alarm_ID), tsm_spv_state_healthy_onst },
  { SIG_THRESHHOLD_TRIGGER, (tsm_spv_state_healthy_ID), tsm_spv_state_healthy_onst },
};

tsm_trans_t tsm_spv_state_alarm_trans[] = {
  { SIG_USR_STOP, (tsm_spv_state_healthy_ID), tsm_spv_state_alarm_onst },
};

tsm_state_desc_t tsm_task_spv_tbl[] = {
  { tsm_spv_state_healthy_ID, tsm_spv_state_healthy_ntry, tsm_spv_state_healthy_exit, tsm_spv_state_healthy_trans, (ui8)(sizeof(tsm_spv_state_healthy_trans) / sizeof(tsm_spv_state_healthy_trans[0])) },
  { tsm_spv_state_alarm_ID, tsm_spv_state_alarm_ntry, tsm_spv_state_alarm_exit, tsm_spv_state_alarm_trans, (ui8)(sizeof(tsm_spv_state_alarm_trans) / sizeof(tsm_spv_state_alarm_trans[0])) },
};

void tnorm_spv_nhler(uedp_msg_t* msg) {
  uedp_tsm_dispatch(&tsm_task_spv, msg);
  system_action_count++;
}

void tsm_spv_state_healthy_ntry(uedp_msg_t* msg) {
  system_action_count++;

  uedp_itnlog_log(
    HAL_GetTick(), ITNLOG_LEVEL_INFO,
    ITNLOG_TAG_FSM, "[SPV] Healthy state entered.\n"
  );

}

void tsm_spv_state_healthy_onst(uedp_msg_t* msg) {
  system_action_count++;

  if (msg->sig == SIG_DIAG_RESULT) {
    int anomaly_score = *(int*)msg->data;
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_INFO,
      ITNLOG_TAG_FSM, "[SPV] Anomaly score received: %d\n", anomaly_score
    );
  } else if (msg->sig == SIG_THRESHHOLD_TRIGGER) {
    uint32_t peak_value = *(uint32_t*)msg->data;
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_WARN,
      ITNLOG_TAG_FSM, "[SPV] Threshold trigger received: %u\n", peak_value
    );
  } else if (msg->sig == SIG_DATA_ABNOMALLY) {
    float high_band_energy = *(float*)msg->data;
    uedp_itnlog_log(
      HAL_GetTick(), ITNLOG_LEVEL_WARN,
      ITNLOG_TAG_FSM, "[SPV] High band energy anomaly detected: %.2f\n", high_band_energy
    );
  }

}

void tsm_spv_state_healthy_exit(uedp_msg_t* msg) {
  system_action_count++;

  uedp_itnlog_log(
    HAL_GetTick(), ITNLOG_LEVEL_INFO,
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
    HAL_GetTick(), ITNLOG_LEVEL_WARN,
    ITNLOG_TAG_FSM, "[SPV] Alarm state entered. Anomaly detected!\n"
  );

}

void tsm_spv_state_alarm_exit(uedp_msg_t* msg) {
  system_action_count++;

  uedp_itnlog_log(
    HAL_GetTick(), ITNLOG_LEVEL_WARN,
    ITNLOG_TAG_FSM, "[SPV] Alarm state exited.\n"
  );

}

void logic_init(void) {
  uedp_task_norm_create(app_task_table);
  uedp_task_poll_create(app_poll_table);
  uedp_tsm_init(&tsm_task_spv, tsm_task_spv_tbl, (ui8)2, tsm_spv_state_healthy_ID, NULL);
  uedp_fsm_init(&fsm_tnorm_acq, fsm_tnorm_acq_state_trigger_onst);
  uedp_msg_t* start_msg = uedp_msg_alloc(TASK_NORM_USR, SIG_STR, 0u);
  if (start_msg) {
    uedp_task_norm_post_msg(TASK_NORM_USR, start_msg); 
  }
  uedp_msg_t* testcase_msg_1 = uedp_msg_alloc(TASK_NORM_USR, SIG_TC_POS_03, 0u);
  if (testcase_msg_1) {
    uedp_task_norm_post_msg(TASK_NORM_USR, testcase_msg_1);
  }
  uedp_msg_t* testcase_msg_2 = uedp_msg_alloc(TASK_NORM_USR, SIG_TC_POS_04, 0u);
  if (testcase_msg_2) {
    uedp_task_norm_post_msg(TASK_NORM_USR, testcase_msg_2);
  }
  uedp_msg_t* testcase_msg_3 = uedp_msg_alloc(TASK_NORM_USR, SIG_TC_POS_05, 0u);
  if (testcase_msg_3) {
    uedp_task_norm_post_msg(TASK_NORM_USR, testcase_msg_3);
  }
  uedp_msg_t* testcase_msg_4 = uedp_msg_alloc(TASK_NORM_USR, SIG_TC_POS_06, 0u);
  if (testcase_msg_4) {
    uedp_task_norm_post_msg(TASK_NORM_USR, testcase_msg_4);
  }
}

void tpoll_led_phler(void) {
  system_action_count++;
    // NOTE - turn on the LED to indicate the system is running

}

void oce_sd_incident_dump_handler(void) {
  /* OUTEXEC OCE_SD_INCIDENT_DUMP, context: NULL, state: READY. */
}

int app_main(void) {
  uedp_core_init();
  logic_init();
  while (1) {
    RETR_STAT retr =  uedp_task_scheduler();
    if (retr == STAT_NRDY) {
      break; 
    }
  }
  return system_action_count;
}
