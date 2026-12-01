//ANCHOR - Architecture-specific implementation for stm32h723 microcontroller
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include "stm32h723.h"
#include "main.h"
#include "uedp_core.h"
#include "uedp_task.h"
#include "uedp_msg.h"
#include "uedp_timer.h"
#include "uedp_itnlog.h"
#include "uedp_fcr.h"

//ANCHOR - Khai báo thư viện encrypt
#include "libcrc8.h"

//ANCHOR - Khai báo thư viện hệ thống
#include "pal_logdp.h"
#include "pal_memrp.h"
#include "pal_rprintf.h"

//ANCHOR - stm32h723 BSP include
#include "stm32h723xx.h"
#include "core_cm7.h"
#include "stm32h7xx.h"
#include "stm32h7xx_hal.h"
#include "stm32h7xx_hal_exti.h"

//CRITICAL - Đảm bảo phải có ủy quyền timer_tick để gắn vào timer phần cứng

extern void uedp_timer_tick(void);

extern UART_HandleTypeDef hlpuart1;
extern I2S_HandleTypeDef hi2s1;

static void stm32h723_log_output(uedp_itnlog_entry_t* entry);

//ANCHOR - Implementation cho uedp_core.h

sta ui8 is_inited = 0x0u;

void uedp_core_init(void) {
  pal_core_init();
  uedp_msg_pool_init();
  uedp_gdp_init();
  uedp_timer_init();
  uedp_itnlog_init();
  pal_logdp_register(stm32h723_log_output);
  uedp_itnlog_set_output(&stm32h723_log_alloc);
  is_inited = 0x1u;
}

//ANCHOR - Implementation cho pal_core.h

//ANCHOR - GVI for PRIMASK register

sta ui32 critical_depth = 0u;
sta ui32 critical_saved_primask = 0u;

void pal_core_init(void) {
  stm32h723_config_exti_swisr();
  stm32h723_uart_bind(&hlpuart1);
  stm32h723_i2s_bind(&hi2s1);
}

//NOTE - not an optimal solution, but currently usable
void pal_enter_critical(void) {
  ui32 primask = __get_PRIMASK();
  __disable_irq();
  if (critical_depth == 0u) {
    critical_saved_primask = primask;
  }
  critical_depth++;
}

void pal_exit_critical(void) {
  if (critical_depth == 0u) {
    return;
  }
  critical_depth--;
  if (critical_depth == 0u) {
    __set_PRIMASK(critical_saved_primask);
  }
}

ui8 pal_math_get_highest_bit32(ui32 mask) {
  if (mask == 0) {
    return -1;
  }
  return 31 - __CLZ(mask);
}

ui32 pal_sys_get_tick(void) {
  return HAL_GetTick();
}

void pal_sys_reset(void) {
  NVIC_SystemReset();
}

void pal_sys_fatal(const char* file, ui32 line, const char* msg) {
  uedp_fcr_raise(UEDP_FCR_PAL_FATAL_API_CALLED, file, line, msg);
}

//ANCHOR - Implementation custom API cho {{arch_name}}.h
/** CRITICAL - 
  * Các parameter <return_type> và <parameters> cần được thay thế bằng kiểu dữ liệu thực tế 
  * theo nhu cầu của người dùng
  */

//NOTE - sleep mode will exit after wake-up source finish
void stm32h723_sleep_exit(void) {
  HAL_SuspendTick();
  HAL_PWR_EnableSleepOnExit();
}

//NOTE - sleep mode will resume after wake-up source finish
void stm32h723_sleep_resume(void) {
  HAL_SuspendTick();
  HAL_PWR_EnterSLEEPMode(PWR_MAINREGULATOR_ON, PWR_SLEEPENTRY_WFI);
}

void stm32h723_wakeup(void) {
  HAL_ResumeTick();
}

//NOTE - using custom interrupt source would be nice instead of binding to specific functional interrupt

void exti_line_0_swi_callback(void) {
  stm32h723_wakeup();
}

sta EXTI_HandleTypeDef EXTI_L0_handler = {
  EXTI_LINE_0,
  &exti_line_0_swi_callback
};

sta EXTI_ConfigTypeDef EXTI_L0_config = {
  EXTI_LINE_0,
  EXTI_MODE_INTERRUPT,
  EXTI_TRIGGER_RISING,
  EXTI_GPIO //NOTE - This is mandatory but not in use
};

void stm32h723_config_exti_swisr(void) {
  if (HAL_EXTI_SetConfigLine(&EXTI_L0_handler, &EXTI_L0_config) != HAL_OK) {
    return;
  }
  HAL_NVIC_SetPriority(EXTI0_IRQn, 5U, 0U);
  HAL_NVIC_EnableIRQ(EXTI0_IRQn);
}

void EXTI0_IRQHandler(void) {
  HAL_EXTI_IRQHandler(&EXTI_L0_handler);
}

void stm32h723_trigger_swisr(ui32 IRQnum) {
  (void)IRQnum;
  HAL_EXTI_GenerateSWI(&EXTI_L0_handler);
}

void stm32h723_systick_tick(void) {
  if (is_inited != 0u) {
    uedp_timer_tick();
  }
}

__attribute__((naked)) void HardFault_Handler(void) {
  __asm volatile (
    " tst lr, #4                                 \n" // Kiểm tra bit 2 của LR (EXC_RETURN)
    " ite eq                                     \n"
    " mrseq r0, msp                              \n" // Bit 2 = 0: Dùng Main Stack (MSP)
    " mrsne r0, psp                              \n" // Bit 2 = 1: Dùng Process Stack (PSP)
    " ldr r1, =internal_hardfault_decoder        \n"
    " bx r1                                      \n"
  );
}

//ANCHOR - Implementation cho internal API handling

UEDP_ATTR_UNUSED void internal_hardfault_decoder(uint32_t *stack);

//ANCHOR -  Định nghĩa các biểu tượng linker script để quản lý bộ nhớ

extern UEDP_ATTR_UNUSED ui32 _etext;            /* End của code section (.text) 				    */
extern UEDP_ATTR_UNUSED ui32 _sidata;           /* Start của initialized data trong FLASH 	*/
extern UEDP_ATTR_UNUSED ui32 _sdata, _edata;    /* RAM initialized data 						        */
extern UEDP_ATTR_UNUSED ui32 _sbss, _ebss;      /* RAM zero-init data 							        */
extern UEDP_ATTR_UNUSED ui32 _estack;           /* Top of Stack 										        */
extern UEDP_ATTR_UNUSED ui32 _end;              /* Start of Heap (thường sau bss) 	        */

#define FLASH_START 0x08000000  /* STM32F1 FLASH Start Address */

/**
 * @brief Định nghĩa hàm nội bộ
 * @attention Do hàm gọi trong asm của HardFault_Handler nên bổ sung thuộc tính unused 
 *            để tránh cảnh báo từ compiler về việc không sử dụng hàm này trong code C thông thường
 */

UEDP_ATTR_UNUSED void internal_hardfault_decoder(uint32_t *stack) {
  // NOTE - Lấy thông tin các thanh ghi CPU trước khi xảy ra fault
  // NOTE - Bổ sung atttribute để tránh warning từ compiler
  UEDP_ATTR_UNUSED uint32_t r0  = stack[0];
  UEDP_ATTR_UNUSED uint32_t r1  = stack[1];
  UEDP_ATTR_UNUSED uint32_t r2  = stack[2];
  UEDP_ATTR_UNUSED uint32_t r3  = stack[3];
  UEDP_ATTR_UNUSED uint32_t r12 = stack[4];
  UEDP_ATTR_UNUSED uint32_t lr  = stack[5]; // Link Register (Địa chỉ trả về trước khi gọi hàm bị lỗi)
  UEDP_ATTR_UNUSED uint32_t pc  = stack[6]; // Program Counter (Địa chỉ chính xác của lệnh gây ra lỗi)
  UEDP_ATTR_UNUSED uint32_t psr = stack[7]; // Program Status Register

  // NOTE - Đọc các thanh ghi cấu hình/chẩn đoán System Control Block (SCB)
  volatile uint32_t cfsr = SCB->CFSR; // Configurable Fault Status Register ( gom MemManage, BusFault, UsageFault)
  volatile uint32_t hfsr = SCB->HFSR; // HardFault Status Register
  volatile uint32_t dfsr = SCB->DFSR; // Debug Fault Status Register
  volatile uint32_t afsr = SCB->AFSR; // Auxiliary Fault Status Register

  // NOTE - Lấy địa chỉ bộ nhớ gây lỗi (nếu có)
  volatile uint32_t mmfar = SCB->MMFAR; // MemManage Fault Address
  volatile uint32_t bfar  = SCB->BFAR;  // BusFault Address

  // NOTE - Giữ chân CPU tại đây để quan sát qua Debugger hoặc log ra UART
  (void)r0; (void)r1; (void)r2; (void)r3; (void)r12; (void)psr;
  (void)cfsr; (void)hfsr; (void)dfsr; (void)afsr; (void)mmfar; (void)bfar;

  /* Do not pass register contents as a string pointer to itnlog: that would
   * dereference an arbitrary address while already handling a fault. */

  // STUB - add persistent log here with Backup Data Registers or external flash memory

  __asm volatile ("bkpt #0"); // Dừng chương trình nếu đang cắm Debugger
  while (1);
}

ui32 stm32h723_get_tick(void) {
  return HAL_GetTick();
}

/** NOTE
 * Khai báo entry mặc định cho toàn bộ tính năng PPLP
 */

sta const uedp_itnlog_entry_t default_entry = {
  UEDP_TASK_NORM_IDLE_ID, // NOTE - IDLE task id
  0x0, // NOTE - No message sig
  0x0,
  0x0,
  (const char*)"0",
  ITNLOG_TAG_PAL,
  ITNLOG_LEVEL_INFO
};

/** NOTE
 * entry của pal_log_dispatch được set global
 * vì 1 số tham số có thể được thay đổi trong quá trình runtime,
 * do đó chỉ cần set entry 1 lần duy nhất
 */

sta uedp_itnlog_entry_t logdp_entry = default_entry;

void stm32h723_log_alloc(const char* param) {
  if (param == NULL) {
    return;
  }
  logdp_entry.msg = param;
  logdp_entry.tmstmp = (ui16)stm32h723_get_tick();
  logdp_entry.hash = crc8((uint8_t*)param, strlen(param), 0xB4);
  pal_logdp_dispatch(&logdp_entry);
}

//ANCHOR - Add instance for stm32h723 peripheral handles

sta UART_HandleTypeDef* i_hlpuart1 = NULL;

sta I2C_HandleTypeDef i_hi2c1;

sta I2S_HandleTypeDef* i_hi2s1 = NULL;
sta OSPI_HandleTypeDef* i_hospi1 = NULL;
sta stm32h723_i2s_rx_cb_t i2s_rx_cb = NULL;

sta DMA_HandleTypeDef i_hdma_spi1_tx;
sta DMA_HandleTypeDef i_hdma_spi1_rx;

//ANCHOR - Add functions to get peripheral instances

void stm32h723_get_i2c_inst(I2C_HandleTypeDef* instance) {
  if (instance != NULL) {
    i_hi2c1 = *instance;
  }
}

void stm32h723_uart_bind(UART_HandleTypeDef* huart) {
  i_hlpuart1 = huart;
}

void stm32h723_get_dma_spi1_tx_inst(DMA_HandleTypeDef* instance) {
  i_hdma_spi1_tx = *instance;
}

void stm32h723_get_dma_spi1_rx_inst(DMA_HandleTypeDef* instance) {
  i_hdma_spi1_rx = *instance;
}

//ANCHOR - Timeout cho UART TX blocking (đồng bộ với pacup)
#define UART_TX_TIMEOUT_MS 100U

RETR_STAT stm32h723_uart_init(void) {
  if (i_hlpuart1 == NULL) return STAT_ERROR;
  return STAT_OK;
}

RETR_STAT stm32h723_uart_write_blocking(const uint8_t* data, ui16 length, ui32 timeout_ms) {
  if (i_hlpuart1 == NULL || data == NULL || length == 0u) {
    return STAT_ERROR;
  }
  return (HAL_UART_Transmit(i_hlpuart1, (uint8_t*)data, length, timeout_ms) == HAL_OK)
      ? STAT_OK : STAT_ERROR;
}

sta void internal_uart_transmit(const uint8_t* data, ui16 size) {
  if (i_hlpuart1 == NULL || data == NULL || size == 0) return;
  (void)HAL_UART_Transmit(i_hlpuart1, (uint8_t*)data, size, UART_TX_TIMEOUT_MS);
}

void stm32h723_i2s_bind(I2S_HandleTypeDef* hi2s) {
  i_hi2s1 = hi2s;
}

void stm32h723_i2s_set_rx_callback(stm32h723_i2s_rx_cb_t cb) {
  i2s_rx_cb = cb;
}

RETR_STAT stm32h723_i2s_rx_start(ui32* buf, ui16 transfer_words) {
  if (i_hi2s1 == NULL || buf == NULL || transfer_words == 0u ||
      i_hi2s1->hdmarx == NULL || i_hi2s1->State != HAL_I2S_STATE_READY) {
    return STAT_ERROR;
  }
  if (HAL_I2S_Receive_DMA(i_hi2s1, (uint16_t*)buf, transfer_words) != HAL_OK) return STAT_ERROR;
  return STAT_OK;
}

RETR_STAT stm32h723_i2s_rx_stop(void) {
  if (i_hi2s1 == NULL || i_hi2s1->hdmarx == NULL) return STAT_ERROR;
  if (i_hi2s1->State == HAL_I2S_STATE_READY) return STAT_OK;
  return (HAL_I2S_DMAStop(i_hi2s1) == HAL_OK) ? STAT_OK : STAT_ERROR;
}

void stm32h723_led_set(bool on) {
  HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

void HAL_I2S_RxHalfCpltCallback(I2S_HandleTypeDef* hi2s) {
  if (hi2s != i_hi2s1 || i2s_rx_cb == NULL) return;
  i2s_rx_cb(STM32H723_I2S_RX_HALF_DONE);
}

void HAL_I2S_RxCpltCallback(I2S_HandleTypeDef* hi2s) {
  if (hi2s != i_hi2s1 || i2s_rx_cb == NULL) return;
  i2s_rx_cb(STM32H723_I2S_RX_DONE);
}

void HAL_I2S_ErrorCallback(I2S_HandleTypeDef* hi2s) {
  if (hi2s != i_hi2s1 || i2s_rx_cb == NULL) return;
  __IO uint32_t status = hi2s->Instance->SR;
  (void)status;
  i2s_rx_cb(STM32H723_I2S_RX_ERROR);
}

void stm32h723_ospi_bind(OSPI_HandleTypeDef* hospi) {
  i_hospi1 = hospi;
}

RETR_STAT stm32h723_ospi_command(OSPI_RegularCmdTypeDef* cmd, ui32 timeout) {
  if (i_hospi1 == NULL || cmd == NULL) return STAT_ERROR;
  if (HAL_OSPI_Command(i_hospi1, cmd, timeout) != HAL_OK) return STAT_ERROR;
  return STAT_OK;
}

RETR_STAT stm32h723_ospi_transmit(OSPI_RegularCmdTypeDef* cmd, ui8* data, ui32 size, ui32 timeout) {
  if (i_hospi1 == NULL || cmd == NULL || data == NULL || size == 0) return STAT_ERROR;
  cmd->NbData = size;
  if (HAL_OSPI_Command(i_hospi1, cmd, timeout) != HAL_OK) return STAT_ERROR;
  if (HAL_OSPI_Transmit(i_hospi1, data, timeout) != HAL_OK) return STAT_ERROR;
  return STAT_OK;
}

RETR_STAT stm32h723_ospi_receive(OSPI_RegularCmdTypeDef* cmd, ui8* data, ui32 size, ui32 timeout) {
  if (i_hospi1 == NULL || cmd == NULL || data == NULL || size == 0) return STAT_ERROR;
  cmd->NbData = size;
  if (HAL_OSPI_Command(i_hospi1, cmd, timeout) != HAL_OK) return STAT_ERROR;
  if (HAL_OSPI_Receive(i_hospi1, data, timeout) != HAL_OK) return STAT_ERROR;
  return STAT_OK;
}

//DEPRECATED - Old TASK - cmake build to remove errors on C/C++ Intellisense

void stm32h723_uart_putc(unsigned char c) {
  uint8_t byte = c;
  internal_uart_transmit(&byte, 1);
}

void stm32h723_uart_write(const uint8_t* data, ui16 len) {
  internal_uart_transmit(data, len);
}

bool stm32h723_uart_isready() {
  return i_hlpuart1 != NULL && i_hlpuart1->gState != HAL_UART_STATE_RESET;
}

sta const uedp_itnlog_entry_t rprintf_entry = default_entry;

/** NOTE
 * rprintf_entry có thể thay đổi runtime nên cho phép const pointer ở khai báo trước,
 * sau đó gán giá trị mới cho các trường trong struct khi cần thiết
 */

pal_rprintf_service_t svc = {
  "uart",
  rprintf_entry,
  &stm32h723_uart_init,
  &stm32h723_uart_putc,
  &stm32h723_uart_write,
  &stm32h723_uart_isready
};

static void stm32h723_log_output(uedp_itnlog_entry_t* entry) {
  if (entry == NULL) {
    return;
  }
  svc.entry = *entry;
  pal_rprintf_flush_entry(&svc);
}

// STUB - In stm32f1xx_it.c has implement IRQ for DMA so no need to reinvent

void stm32h723_check_hardfault_reason(char* retr) {
  /** NOTE
   * The result has aleady been logged in internal_hardfault_decoder, so just return a simple message
   * However, the itnlog is not bene implemented to be persisted
   * so the user can implement their own persistent log mechanism to store the hardfault reason for later analysis
   */
}

//TASK - Add I2S-SPI1 DMA TX/RX functions for stm32h723
//TASK - Add OCTOSPI DMA TX/RX functions for stm32h723
//TASK - Add SDMMC command tables 
