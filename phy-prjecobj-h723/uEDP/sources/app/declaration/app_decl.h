//ANCHOR - Application declaration header file
#ifndef __APP_DECL_H__
  #define __APP_DECL_H__

  //ANCHOR - Khai báo các thư viện cần thiết cho ứng dụng

  #include "uedp_core.h"
  #include "uedp_task.h"
  #include "uedp_tsm.h"
  #include "uedp_fsm.h"
  #include "uedp_msg.h"
  #include "uedp_timer.h"

  /** ANCHOR - Khai báo tác vụ norm
   * @note Tác vụ phải khai báo đúng định dạng `0xEx`
   *   x bắt đầu từ 6 trở đi. Giới hạn tối đa là 0xEF (15 tác vụ)
   * @example
   *   #define TASK_NORM_A_ID (0xE6u)
   *   #define TASK_NORM_B_ID (0xE7u)
   * @attention Xin đừng sửa đổi, tự động sinh bởi Kconfiglib và Jinja2
   */
  
  #define TASK_NORM_USR        (0xE3u)
  #define TASK_NORM_ACQ        (0xE4u)
  #define TASK_NORM_DSP        (0xE5u)
  #define TASK_NORM_AI2        (0xE6u)
  #define TASK_NORM_SPV        (0xE7u)
  
  /** ANCHOR - Khai báo tác vụ poll
   * @note Tác vụ phải khai báo đúng định dạng `0xDx`
   *   x bắt đầu từ 4 trở đi. Giới hạn tối đa là 0xDF (8 tác vụ)
   * @example
   *   #define TASK_POLL_A_ID (0xD4u)
   *   #define TASK_POLL_B_ID (0xD5u)
   * @attention Xin đừng sửa đổi, tự động sinh bởi Kconfiglib và Jinja2
   */

  #define TASK_POLL_LED        (0xD0u)
  
  /** ANCHOR - Khai báo tín hiệu giao tiếp giữa các tác vụ
   * @attention Tác vụ phải khai báo đúng định dạng `0x0x`
   *   x bắt đầu từ 1 trở đi. Không nên vượt quá 0x7F 
   * để tránh trùng với tín hiệu nội bộ của hệ thống UEDP
   * @example
   *   #define SIG_USR_START     (0x01u)
   *   #define SIG_USR_STOP      (0x02u)
   *   #define SIG_TSK_A_TO_B    (0x03u)
   *   #define SIG_TSK_B_TO_A    (0x04u)
   * @attention Xin đừng sửa đổi, tự động sinh bởi Kconfiglib và Jinja2
   */
  
  #define SIG_USR_START        (0x01u)
  #define SIG_USR_STOP         (0x02u)
  #define SIG_DMA_CALL         (0x03u)
  #define SIG_TIMER_TRIGGER    (0x04u)
  #define SIG_FRAME_READY      (0x05u)
  #define SIG_FEATURE_READY    (0x06u)
  #define SIG_DIAG_RESULT      (0x07u)
  #define SIG_WARMUP_TIMEOUT   (0x08u)
  #define SIG_THRESHHOLD_TRIGGER (0x09u)
  #define SIG_DATA_ABNOMALLY   (0x0Au)
  #define SIG_DMA_ERROR        (0x0Bu)
  #define SIG_STORAGE_READY    (0x0Cu)
  
  /** ANCHOR - Khai báo message queue cho các tác vụ
   * @note Mỗi tác vụ sẽ có một hàng đợi tin nhắn riêng biệt
   *   Tùy thuộc vào nhu cầu của ứng dụng để điều chỉnh kích thước của hàng đợi, 
   *   nhưng cần đảm bảo không vượt quá giới hạn của hệ thống UEDP
   * @example 
   *   extern uedp_msg_t* usr_msgq[8];
   *   extern uedp_msg_t* a_q_msgq[8];
   *   extern uedp_msg_t* b_q_msgq[8];
   * @attention Xin đừng sửa đổi, tự động sinh bởi Kconfiglib và Jinja2
   */
  
  extern uedp_msg_t* tnorm_usr_msgq[UEDP_TASK_MSG_QUEUE_SIZE];
  extern uedp_msg_t* tnorm_acq_msgq[UEDP_TASK_MSG_QUEUE_SIZE];
  extern uedp_msg_t* tnorm_dsp_msgq[UEDP_TASK_MSG_QUEUE_SIZE];
  extern uedp_msg_t* tnorm_ai2_msgq[UEDP_TASK_MSG_QUEUE_SIZE];
  extern uedp_msg_t* tnorm_spv_msgq[UEDP_TASK_MSG_QUEUE_SIZE];
  
  /** ANCHOR - Khai báo biến đếm hoạt động của hệ thống
   * @attention Nên khuyến khích sử dụng biến này để theo dõi số lượng hành động 
   *   đã thực hiện trong hệ thống khi task_scheduler được gọi,
   *   đặc biệt hữu ích trong các bài test để xác nhận rằng hệ thống đang hoạt động như mong đợi 
   *   và để phát hiện các vấn đề tiềm ẩn như vòng lặp vô hạn hoặc tắc nghẽn trong scheduler.
   */

  extern uint32_t system_action_count;

  /** ANCHOR - Khai báo các hàm handler cho các task norm
   * @attention Xin đừng sửa đổi, tự động sinh bởi Kconfiglib và Jinja2
   */

  void tnorm_usr_nhler(uedp_msg_t* msg);
  void tnorm_acq_nhler(uedp_msg_t* msg);
  void tnorm_dsp_nhler(uedp_msg_t* msg);
  void tnorm_ai2_nhler(uedp_msg_t* msg);
  void tnorm_spv_nhler(uedp_msg_t* msg);
  
  /** ANCHOR - Khai báo các hàm handler cho các task poll
   * @attention Xin đừng sửa đổi, tự động sinh bởi Kconfiglib và Jinja2
   */
  
  void tpoll_led_phler();
  
  /** ANCHOR - Khai báo các hàm on-entry/exit (tsmio) cho các trạng thái TSM (nếu có)
   * @attention Xin đừng sửa đổi, tự động sinh bởi Kconfiglib và Jinja2
   */
  
  void tsm_task_spv_state_alarm_ntry(uedp_msg_t* msg);
  void tsm_task_spv_state_alarm_exit(uedp_msg_t* msg);
  void tsm_task_spv_state_warning_ntry(uedp_msg_t* msg);
  void tsm_task_spv_state_warning_exit(uedp_msg_t* msg);
  
  void tsm_task_spv_state_healthy_ntry(uedp_msg_t* msg);
  void tsm_task_spv_state_healthy_exit(uedp_msg_t* msg);
  
  /** ANCHOR - Khai báo các hàm on-state (aka on_actv) cho các trạng thái TSM (nếu có)
   * @attention Xin đừng sửa đổi, tự động sinh bởi Kconfiglib và Jinja2
   */
  
  void tsm_task_spv_state_alarm_onst(uedp_msg_t* msg);
  void tsm_task_spv_state_healthy_onst(uedp_msg_t* msg);
  void tsm_task_spv_state_warning_onst(uedp_msg_t* msg);
  
  /** ANCHOR - Khai báo các state_handler cho các trạng thái FSM (nếu có)
   * @attention Xin đừng sửa đổi, tự động sinh bởi Kconfiglib và Jinja2
   */

  void fsm_tnorm_acq_state_idle_onst(uedp_msg_t* msg);
  void fsm_tnorm_acq_state_streaming_onst(uedp_msg_t* msg);
  void fsm_tnorm_acq_state_trigger_onst(uedp_msg_t* msg);
  void fsm_tnorm_acq_state_warmup_onst(uedp_msg_t* msg);
  
  // ANCHOR - Khai báo khác (nếu có)

  int app_main(void);

#endif //__APP_DECL_H__