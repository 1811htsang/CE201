// Linux-only deterministic I2S data source used to exercise the application pipeline.
#ifndef UEDP_LINUX_SPECIFIC_H
#define UEDP_LINUX_SPECIFIC_H

#include <stdbool.h>
#include <stdint.h>
#include "pal_core.h"

typedef enum {
  SPECIFIC_I2S_RX_DONE = 0U,
  SPECIFIC_I2S_RX_ERROR = 1U,
  SPECIFIC_I2S_RX_HALF_DONE = 2U
} specific_i2s_event_t;

typedef void (*specific_i2s_rx_callback_t)(specific_i2s_event_t event);

typedef struct {
  uint64_t audio_frames_generated;
  uint32_t dma_half_callbacks;
  uint32_t dma_error_callbacks;
  uint32_t configured_frequency_hz;
  uint32_t configured_amplitude;
} specific_mock_stats_t;

void specific_i2s_set_rx_callback(specific_i2s_rx_callback_t callback);
RETR_STAT specific_i2s_rx_start(uint32_t *buffer, uint16_t transfer_words);
RETR_STAT specific_i2s_rx_stop(void);
void specific_led_set(bool on);

/* Runtime controls are read from UEDP_MOCK_* environment variables at start:
 *   UEDP_MOCK_WAVEFORM=sine|silence|impulse
 *   UEDP_MOCK_FREQUENCY_HZ=1..15999 (sine mode; default 1000)
 *   UEDP_MOCK_AMPLITUDE=0..32767 (default 12000)
 *   UEDP_MOCK_BLOCK_PERIOD_US=100..1000000 (default 16000)
 *   UEDP_MOCK_CAPTURE_MS=1..600000 (default 10500)
 */
uint32_t specific_acquisition_timeout_ms(void);
bool specific_simulation_complete(void);
void specific_get_mock_stats(specific_mock_stats_t *stats);
void specific_idle_wait(void);
void specific_cleanup(void);

#endif
