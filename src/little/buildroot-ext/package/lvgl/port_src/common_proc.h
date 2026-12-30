#ifndef __COMMON_PROC_H__
#define __COMMON_PROC_H__

/*********************
 *      INCLUDES
 *********************/
#include <stdint.h>

// ====================== 宏定义 ======================
// fs_proc.c
#define SAVE_PATH_ROOT "/sharefs/patient_information"                        // 存储路径根目录
#define OUTPUT_PATH "/media/usb0/patient_information"          // 定义患者文件输出在U盘中的路径
// 缓冲区大小定义
#define MAX_PATH_SIZE             192   // 通用路径缓冲区大小
#define MAX_FOLDER_PATH_SIZE      128    // 患者文件路径大小
#define MAX_FOLDER_NAME_SIZE      64    // 患者文件名大小

//msg_uart_proc.c
#define IPC_MSG_QUEUE_MAX_COUNT 100   // 消息队列最大容量
#define IPC_MSG "my_app"                // 需要与大核一致

// io_proc.c
// 按键使用实际GPIO编号
#define IMG_FREEZE      31  // 图像冻结
#define LED_KEY         32  // LED亮度
#define IMG_CAPTURE     33  // 图像捕获
#define IMG_SCALE       34  // 图像缩放
#define MASK_MODE       35  // 边框类型
#define VID_RECORD      36  // 视频录制
#define WB_KEY          37  // 白平衡

#define LIGHT_LED1      14
#define LIGHT_LED2      15
#define LIGHT_LED3      16
#define SCALE_LED1      17
#define SCALE_LED2      18
#define SCALE_LED3      19
#define RECORD_LED      21

#define RECORDING_STATE_STOPPED  0   // 录像停止
#define RECORDING_STATE_RECORDING 1  // 录像中
#define PWM_PATH "/sys/class/pwm/pwmchip0/pwm0"     // 定义PWM sysfs接口路径
#define PWM_STEP 30                                 // 定义PWM亮度调节步长（百分比）

// ====================== 枚举定义 ======================
// fs_proc.c

//msg_uart_proc.c
typedef enum {
    MSG_CMD_SENDMSG,
    MSG_CMD_SENDMSG_RESULT,
    MSG_CMD_STARTREC,
    MSG_CMD_STARTREC_RESULT,
    MSG_CMD_STOPREC,
    MSG_CMD_STOPREC_RESULT,
    MSG_CMD_DUMPPIC,
    MSG_CMD_DUMPPIC_RESULT,
    MSG_CMD_WBCTRL,
    MSG_CMD_WBCTRL_RESULT,
    MSG_CMD_FREEZE,
    MSG_CMD_FREEZE_RESULT,
    MSG_CMD_ERROR,
} msg_cmd_e;

typedef enum {
    UI_CMD_SENDMSG_RESULT,
    UI_CMD_STARTREC_RESULT,
    UI_CMD_STOPREC_RESULT,
    UI_CMD_DUMPPIC_RESULT,
    UI_CMD_WBCTRL_RESULT,
    UI_CMD_ERROR,
    UI_CMD_GPIO_KEY,
} ui_cmd_e;

// ====================== 变量声明 ======================
// fs_proc.c
extern int dir_counter;
extern char folder_name_ID[MAX_FOLDER_NAME_SIZE];
extern char folder_path_ID[MAX_FOLDER_PATH_SIZE];

//msg_uart_proc.c

// io_proc.c
extern uint8_t recording_state;           // 录像状态（0:停止，1:录像中）

// ====================== 函数声明 ======================
// fs_proc.c
/**
 * @brief 递归创建目录（类似于 mkdir -p）
 * @param path 要创建的目录路径
 * @return 成功返回0，失败返回-1
 */
int mkdir_p(const char *path);

/**
 * @brief 初始化患者ID系统
 * 程序启动时调用一次，用于设置初始的目录计数器和路径
 */
void patient_system_init(void);

int mount_usb(void);
int umount_usb(void);
// int export_data();
// int clean_data();

//msg_uart_proc.c
// ---------- 核间通信函数 ----------
int msg_proc_init(void);
void msg_deinit(void);
int ui_msg_proc(void);
int ui_post_gpio_key(int gpio);
int msg_send_cmd(uint32_t cmd);
int msg_send_cmd_with_data(uint32_t cmd, void *payload, uint32_t payload_len);
// ---------- 串口通信函数 ----------
int uart_init(void);                                                                                   // 初始化串口
int uart_send(const char *data, uint32_t len);                                                        // 发送数据
void uart_deinit(void);                                                                                // 关闭串口
int uart_send_cmd(uint8_t cmd_id, const uint8_t *body, uint32_t body_len);                        // 发送命令

// io_proc.c
// ---------- PWM函数 ----------
void pwm_user_init(void);
void pwm_enable(int enable);
// ---------- GPIO函数 ----------
void gpio_key_pressed(int gpio);
void record_result(int cmd);
int record_busy(void);
void gpio_user_init(void);
void gpio_deinit(void);

#endif /* __COMMON_PROC_H */