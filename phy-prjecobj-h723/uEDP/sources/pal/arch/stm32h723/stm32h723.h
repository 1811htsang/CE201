//ANCHOR - Architecture-specific header for stm32h723 microcontroller
#ifndef __STM32H723_H__
  #define __STM32H723_H__

  //ANCHOR - Khai báo các thư viện cần thiết cho ứng dụng
  #include <stdbool.h>
  #include "pal_core.h"
  #include "stm32h7xx_hal.h"

  /** ANCHOR - Khai báo custom API
   * @attention Xin đừng sửa đổi, tự động sinh bởi Kconfiglib và Jinja2
   */

  void stm32h723_sleep_exit(void);

  void stm32h723_sleep_resume(void);

  void stm32h723_config_exti_swisr(void);

  void stm32h723_trigger_swisr(ui32 IRQnum);

  void stm32h723_wakeup(void);

  void stm32h723_check_hardfault_reason(char* retr);

  ui32 stm32h723_get_tick(void);

  void stm32h723_log_alloc(const char* param);

  void stm32h723_get_i2c_inst(I2C_HandleTypeDef* instance);

  /** ANCHOR - USART1 API
   * @attention huart phải là handle đã được HAL_UART_Init() bởi CubeIDE (MX_USART1_UART_Init)
   * @attention DMA TX/RX được CubeIDE liên kết vào huart qua __HAL_LINKDMA, PAL không cần handle DMA riêng
   */
  void stm32h723_uart_bind(UART_HandleTypeDef* huart);

  RETR_STAT stm32h723_uart_write_blocking(const uint8_t* data, ui16 length, ui32 timeout_ms);

  void stm32h723_get_dma_spi1_tx_inst(DMA_HandleTypeDef* instance);

  void stm32h723_get_dma_spi1_rx_inst(DMA_HandleTypeDef* instance);

  /** ANCHOR - I2S1 (SPI1) API
   * @attention hi2s phải là handle đã được HAL_I2S_Init() bởi CubeIDE (MX_I2S1_Init)
   * @attention buf phải nằm trong RAM DMA-accessible (RAM_D1/D2/D3), không dùng DTCMRAM
  * @attention transfer_words là số phần tử DMA; với cấu hình 24-bit, buffer phải là uint32_t và DMA phải dùng WORD alignment.
   * @attention callback chạy trong ngữ cảnh ISR, chỉ gọi các hàm ISR-safe
   */
  typedef enum stm32h723_i2s_event {
    STM32H723_I2S_RX_DONE      = 0x00U,
    STM32H723_I2S_RX_ERROR     = 0x01U,
    STM32H723_I2S_RX_HALF_DONE = 0x02U
  } stm32h723_i2s_event_t;

  typedef void (*stm32h723_i2s_rx_cb_t)(stm32h723_i2s_event_t event);

  void stm32h723_i2s_bind(I2S_HandleTypeDef* hi2s);

  void stm32h723_i2s_set_rx_callback(stm32h723_i2s_rx_cb_t cb);

  RETR_STAT stm32h723_i2s_rx_start(ui32* buf, ui16 transfer_words);

  RETR_STAT stm32h723_i2s_rx_stop(void);

  void stm32h723_led_set(bool on);

  void stm32h723_systick_tick(void);

  /** ANCHOR - SDMMC1 API (SD card, polling)
   * @attention hsd phải là handle đã được HAL_SD_Init() bởi CubeIDE (MX_SDMMC1_SD_Init)
   * @attention buf phải nằm trong RAM DMA-accessible (RAM_D1/D2/D3), không dùng DTCMRAM
   * @attention timeout_ms là timeout polling của HAL_SD_ReadBlocks/WriteBlocks
   */
  void stm32h723_sd_bind(SD_HandleTypeDef* hsd);

  RETR_STAT stm32h723_sd_read_blocks(uint8_t* buf, ui32 block_addr, ui32 num_blocks, ui32 timeout_ms);

  RETR_STAT stm32h723_sd_write_blocks(const uint8_t* buf, ui32 block_addr, ui32 num_blocks, ui32 timeout_ms);

  RETR_STAT stm32h723_sd_get_card_state(void);

#endif // __STM32H723_H__
