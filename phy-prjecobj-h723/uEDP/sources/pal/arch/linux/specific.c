#define _POSIX_C_SOURCE 200809L
#include "specific.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SPECIFIC_SAMPLE_RATE_HZ       32000U
#define SPECIFIC_DEFAULT_FREQUENCY_HZ 1000U
#define SPECIFIC_DEFAULT_AMPLITUDE    12000U
#define SPECIFIC_DEFAULT_PERIOD_US    16000U
#define SPECIFIC_DEFAULT_CAPTURE_MS   10500U
#define SPECIFIC_MIN_PERIOD_US        100U
#define SPECIFIC_MAX_PERIOD_US        1000000U
#define SPECIFIC_MAX_CAPTURE_MS       600000U
#define SPECIFIC_TWO_PI               6.28318530717958647692

typedef enum {
  WAVEFORM_SINE = 0,
  WAVEFORM_SILENCE,
  WAVEFORM_IMPULSE
} waveform_t;

static pthread_mutex_t state_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_t producer_thread;
static bool producer_thread_created;
static bool producer_running;
static bool stop_requested;
static bool has_started;
static bool simulation_complete;
static bool led_is_on;
static uint32_t *dma_buffer;
static uint16_t dma_transfer_words;
static uint32_t block_period_us = SPECIFIC_DEFAULT_PERIOD_US;
static uint32_t capture_timeout_ms = SPECIFIC_DEFAULT_CAPTURE_MS;
static uint32_t signal_frequency_hz = SPECIFIC_DEFAULT_FREQUENCY_HZ;
static uint32_t signal_amplitude = SPECIFIC_DEFAULT_AMPLITUDE;
static waveform_t waveform = WAVEFORM_SINE;
static specific_i2s_rx_callback_t rx_callback;
static specific_mock_stats_t mock_stats;

static uint32_t read_env_u32(const char *name, uint32_t fallback,
                             uint32_t min_value, uint32_t max_value) {
  const char *text = getenv(name);
  char *end = NULL;
  unsigned long value;

  if (text == NULL || *text == '\0') {
    return fallback;
  }
  errno = 0;
  value = strtoul(text, &end, 10);
  if (errno != 0 || end == text || *end != '\0' ||
      value < min_value || value > max_value) {
    return fallback;
  }
  return (uint32_t)value;
}

static void read_simulation_config(void) {
  const char *waveform_name;

  block_period_us = read_env_u32("UEDP_MOCK_BLOCK_PERIOD_US",
                                 SPECIFIC_DEFAULT_PERIOD_US,
                                 SPECIFIC_MIN_PERIOD_US,
                                 SPECIFIC_MAX_PERIOD_US);
  capture_timeout_ms = read_env_u32("UEDP_MOCK_CAPTURE_MS",
                                    SPECIFIC_DEFAULT_CAPTURE_MS,
                                    1U,
                                    SPECIFIC_MAX_CAPTURE_MS);
  signal_frequency_hz = read_env_u32("UEDP_MOCK_FREQUENCY_HZ",
                                     SPECIFIC_DEFAULT_FREQUENCY_HZ,
                                     1U,
                                     (SPECIFIC_SAMPLE_RATE_HZ / 2U) - 1U);
  signal_amplitude = read_env_u32("UEDP_MOCK_AMPLITUDE",
                                  SPECIFIC_DEFAULT_AMPLITUDE,
                                  0U,
                                  32767U);

  waveform_name = getenv("UEDP_MOCK_WAVEFORM");
  waveform = WAVEFORM_SINE;
  if (waveform_name != NULL && strcmp(waveform_name, "silence") == 0) {
    waveform = WAVEFORM_SILENCE;
  } else if (waveform_name != NULL && strcmp(waveform_name, "impulse") == 0) {
    waveform = WAVEFORM_IMPULSE;
  }
}

static void add_microseconds(struct timespec *time, uint32_t microseconds) {
  time->tv_sec += (time_t)(microseconds / 1000000U);
  time->tv_nsec += (long)(microseconds % 1000000U) * 1000L;
  if (time->tv_nsec >= 1000000000L) {
    time->tv_sec++;
    time->tv_nsec -= 1000000000L;
  }
}

static int16_t make_sample(uint64_t sample_index) {
  double phase;
  double value;

  if (waveform == WAVEFORM_SILENCE || signal_amplitude == 0U) {
    return 0;
  }
  if (waveform == WAVEFORM_IMPULSE) {
    return (sample_index % SPECIFIC_SAMPLE_RATE_HZ) == 0U
        ? (int16_t)signal_amplitude : 0;
  }

  phase = SPECIFIC_TWO_PI * (double)signal_frequency_hz *
          (double)sample_index / (double)SPECIFIC_SAMPLE_RATE_HZ;
  value = (double)signal_amplitude * sin(phase);
  if (value > 32767.0) value = 32767.0;
  if (value < -32768.0) value = -32768.0;
  return (int16_t)value;
}

static void *produce_i2s_blocks(void *unused) {
  struct timespec deadline;
  uint64_t sample_index = 0U;
  uint8_t half = 0U;
  const uint16_t half_words = (uint16_t)(dma_transfer_words / 2U);
  const uint32_t frames_per_half = (uint32_t)half_words / 2U;

  (void)unused;
  clock_gettime(CLOCK_MONOTONIC, &deadline);
  add_microseconds(&deadline, block_period_us);

  for (;;) {
    uint32_t *buffer;
    specific_i2s_rx_callback_t callback;
    bool should_stop;

    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, NULL) == EINTR) {
    }
    add_microseconds(&deadline, block_period_us);

    pthread_mutex_lock(&state_mutex);
    should_stop = stop_requested;
    buffer = dma_buffer;
    callback = rx_callback;
    pthread_mutex_unlock(&state_mutex);
    if (should_stop || buffer == NULL || callback == NULL) {
      break;
    }

    uint32_t offset = half == 0U ? 0U : (uint32_t)half_words;
    for (uint32_t frame = 0U; frame < frames_per_half; ++frame) {
      int16_t sample = make_sample(sample_index++);
      uint32_t word = offset + frame * 2U;
      /* The app's I2S24 decoder consumes the signed high 16 bits. */
      buffer[word] = (uint32_t)(int32_t)sample << 16;
      buffer[word + 1U] = 0U;
    }

    pthread_mutex_lock(&state_mutex);
    mock_stats.audio_frames_generated += frames_per_half;
    mock_stats.dma_half_callbacks++;
    pthread_mutex_unlock(&state_mutex);

    callback(half == 0U ? SPECIFIC_I2S_RX_HALF_DONE : SPECIFIC_I2S_RX_DONE);
    half ^= 1U;
  }

  pthread_mutex_lock(&state_mutex);
  producer_running = false;
  simulation_complete = has_started;
  pthread_mutex_unlock(&state_mutex);
  return NULL;
}

void specific_i2s_set_rx_callback(specific_i2s_rx_callback_t callback) {
  pthread_mutex_lock(&state_mutex);
  rx_callback = callback;
  pthread_mutex_unlock(&state_mutex);
}

RETR_STAT specific_i2s_rx_start(uint32_t *buffer, uint16_t transfer_words) {
  if (buffer == NULL || transfer_words < 4U || (transfer_words % 4U) != 0U) {
    return STAT_ERROR;
  }

  pthread_mutex_lock(&state_mutex);
  if (producer_running || producer_thread_created || rx_callback == NULL) {
    pthread_mutex_unlock(&state_mutex);
    return STAT_BUSY;
  }

  read_simulation_config();
  memset(&mock_stats, 0, sizeof(mock_stats));
  mock_stats.configured_frequency_hz = signal_frequency_hz;
  mock_stats.configured_amplitude = signal_amplitude;
  dma_buffer = buffer;
  dma_transfer_words = transfer_words;
  stop_requested = false;
  has_started = true;
  simulation_complete = false;
  producer_running = true;

  if (pthread_create(&producer_thread, NULL, produce_i2s_blocks, NULL) != 0) {
    producer_running = false;
    simulation_complete = true;
    dma_buffer = NULL;
    pthread_mutex_unlock(&state_mutex);
    return STAT_ERROR;
  }
  producer_thread_created = true;
  pthread_mutex_unlock(&state_mutex);
  return STAT_OK;
}

RETR_STAT specific_i2s_rx_stop(void) {
  pthread_t thread;
  bool join_thread;

  pthread_mutex_lock(&state_mutex);
  if (!producer_thread_created) {
    simulation_complete = has_started;
    producer_running = false;
    pthread_mutex_unlock(&state_mutex);
    return STAT_OK;
  }
  stop_requested = true;
  thread = producer_thread;
  join_thread = true;
  pthread_mutex_unlock(&state_mutex);

  if (join_thread && pthread_join(thread, NULL) != 0) {
    return STAT_ERROR;
  }

  pthread_mutex_lock(&state_mutex);
  producer_thread_created = false;
  producer_running = false;
  simulation_complete = has_started;
  dma_buffer = NULL;
  pthread_mutex_unlock(&state_mutex);
  return STAT_OK;
}

void specific_led_set(bool on) {
  pthread_mutex_lock(&state_mutex);
  led_is_on = on;
  pthread_mutex_unlock(&state_mutex);
}

uint32_t specific_acquisition_timeout_ms(void) {
  pthread_mutex_lock(&state_mutex);
  if (!has_started) {
    capture_timeout_ms = read_env_u32("UEDP_MOCK_CAPTURE_MS",
                                     SPECIFIC_DEFAULT_CAPTURE_MS,
                                     1U,
                                     SPECIFIC_MAX_CAPTURE_MS);
  }
  uint32_t timeout = capture_timeout_ms;
  pthread_mutex_unlock(&state_mutex);
  return timeout;
}

bool specific_simulation_complete(void) {
  bool complete;
  pthread_mutex_lock(&state_mutex);
  complete = has_started && simulation_complete && !producer_running;
  pthread_mutex_unlock(&state_mutex);
  return complete;
}

void specific_get_mock_stats(specific_mock_stats_t *stats) {
  if (stats == NULL) {
    return;
  }
  pthread_mutex_lock(&state_mutex);
  *stats = mock_stats;
  pthread_mutex_unlock(&state_mutex);
}

void specific_idle_wait(void) {
  struct timespec pause = { .tv_sec = 0, .tv_nsec = 100000L };
  (void)nanosleep(&pause, NULL);
}

void specific_cleanup(void) {
  (void)specific_i2s_rx_stop();
  pthread_mutex_lock(&state_mutex);
  rx_callback = NULL;
  led_is_on = false;
  pthread_mutex_unlock(&state_mutex);
}
