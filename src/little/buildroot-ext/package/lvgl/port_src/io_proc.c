#include "common_proc.h"
#include "ui/ui.h"

#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <pthread.h>
#include <linux/gpio.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <linux/i2c-dev.h>
#include <ctype.h>

////////////////////////////////////////////////////////////////////////////////////////////
// PWM
static const char *const led_labels[] = {
    "LED亮度: 0", "LED亮度: 1级", "LED亮度: 2级", "LED亮度: 3级"
};
enum { LED_MAX_LEVEL = sizeof(led_labels) / sizeof(led_labels[0]) - 1 };
static int led_level = LED_MAX_LEVEL;  // 上电默认 3 级，90%
static int pwm_ready;

/**
 * @brief 向PWM属性文件写入值
 * @param attr 属性名称（如："period", "duty_cycle", "enable"）
 * @param value 要写入的字符串值
 * 
 * 该函数打开指定的PWM属性文件，写入字符串值，然后关闭文件
 * 如果打开或写入失败，会通过perror输出错误信息
 */
static int write_pwm_attr(const char *attr, const char *value) {
    char path[128];
    snprintf(path, sizeof(path), "%s/%s", PWM_PATH, attr);

    int fd = open(path, O_WRONLY);
    if (fd < 0) {
        perror(path);
        return -1;
    }

    ssize_t written = write(fd, value, strlen(value));
    if (written != (ssize_t)strlen(value)) {
        if (written >= 0) errno = EIO;
        perror(path);
        close(fd);
        return -1;
    }

    close(fd);
    return 0;
}

/**
 * @brief PWM初始化函数
 * 
 * 导出PWM0通道，使其在sysfs中可用
 * 导出成功后，系统会在/sys/class/pwm/pwmchip0/目录下创建pwm0目录
 */
static void pwm_init() {
    // 尝试导出 pwm0
    int fd = open("/sys/class/pwm/pwmchip0/export", O_WRONLY);
    if (fd >= 0) {
        write(fd, "0", 1);
        close(fd);
        usleep(100000);  // 等待系统创建pwm0目录
    }
}

/**
 * @brief 设置PWM参数
 * @param freq_hz PWM频率（单位：Hz）
 * @param duty_percent 占空比（单位：百分比，0-100）
 * 
 * 将频率转换为周期（纳秒），然后计算占空比时间
 * 注意：period_ns = 1秒 / 频率，1秒 = 10^9纳秒
 */
static int pwm_set(int freq_hz, float duty_percent) {
    int period_ns = 1000000000 / freq_hz;
    int duty_ns = (int)(period_ns * duty_percent / 100.0f);

    char buf[32];

    snprintf(buf, sizeof(buf), "%d", period_ns);
    if (write_pwm_attr("period", buf) < 0) return -1;

    snprintf(buf, sizeof(buf), "%d", duty_ns);
    return write_pwm_attr("duty_cycle", buf);
}

/**
 * @brief 使能或禁用PWM输出
 * @param enable 1:使能PWM输出，0:禁用PWM输出
 */
void pwm_enable(int enable) {
    write_pwm_attr("enable", enable ? "1" : "0");
}

/**
 * @brief 用户PWM初始化函数
 * 
 * 初始化PWM并设置初始参数：
 * 1. 导出PWM0通道
 * 2. 设置频率为50kHz，占空比为90%
 * 3. 使能PWM输出
 */
void pwm_user_init() {
    pwm_init();
    pwm_ready = pwm_set(50000, led_level * PWM_STEP) == 0 &&
                write_pwm_attr("enable", "1") == 0;
    if (!pwm_ready) {
        fprintf(stderr, "PWM init failed, LED keys disabled\n");
        return;
    }
    printf("PWM init success\n");
}

// 仅在主线程处理按键，确保占空比写入和 LVGL 提示顺序一致。
void pwm_adjust_led(int increase)
{
    if (!pwm_ready) return;

    int next = led_level + (increase ? 1 : -1);
    if (next < 0) next = 0;
    if (next > LED_MAX_LEVEL) next = LED_MAX_LEVEL;

    if (next != led_level && pwm_set(50000, next * PWM_STEP) < 0) return;
    led_level = next;
    msg_append(led_labels[led_level]);
    printf("LED亮度:%d%%\n", led_level * PWM_STEP);
}

////////////////////////////////////////////////////////////////////////////////////////////
// GPIO
typedef struct { /* * GPIO信息结构体 * 用于存储GPIO相关的状态和配置信息 */
    int gpiochip; //  GPIO芯片号
    int fd_in;   // event_req.fd,GPIO输入文件描述符
    int fd_out;  // req.fd, GPIO输出文件描述符
    gpio_callback_t callback; //  GPIO回调函数指针，用于处理GPIO事件
    void *user_data; //  用户数据指针，可用于传递自定义数据到回调函数
    pthread_t thread; //  线程ID，用于GPIO事件处理线程
    struct gpiohandle_data out_data; //  GPIO输出数据结构，用于存储GPIO的输出状态
    int valid; //  标志位，表示GPIO是否有效/已初始化
    int busy; //  标志位，表示GPIO是否正在被使用/忙状态
} gpio_info_t;

static gpio_info_t gpios[MAX_GPIOS];
static int gpio_count = 0;
uint8_t recording_state = RECORDING_STATE_STOPPED;  // 记录当前录像状态，初始为停止状态


static void* gpio_thread_func(void *arg)                            // GPIO事件处理线程函数
{
    gpio_info_t *gpio = (gpio_info_t *)arg;
    struct gpioevent_data event_data;
    uint64_t last_event_ns = 0;
    struct pollfd poll_fd = {
        .fd = gpio->fd_in,
        .events = POLLIN
    };

    while (1) {                                                     // 不断循环等待GPIO事件
        int ret = poll(&poll_fd, 1, -1);
        if (ret < 0 && errno == EINTR) continue;
        if (ret <= 0 || !(poll_fd.revents & POLLIN)) break;
        ssize_t n = read(gpio->fd_in, &event_data, sizeof(event_data));
        if (n < 0 && errno == EINTR) continue;
        if (n != sizeof(event_data)) break;

        // 每个按键线程独立消抖，避免在初始化期间遍历仍在增加的 GPIO 列表。
        if (last_event_ns && event_data.timestamp - last_event_ns < 300000000ULL)
            continue;
        last_event_ns = event_data.timestamp;
        if (gpio->callback)
            gpio->callback(gpio->gpiochip, gpio->user_data);
    }
    return NULL;
}

static int gpio_add_input(int gpiochip, gpio_callback_t cb, unsigned int eventflags, void *user_data)   // 添加GPIO输入线程
{
    if (gpio_count >= MAX_GPIOS) return -1;                     // 检查是否已达到最大GPIO数量限制

    char path[32];
    snprintf(path, sizeof(path), "/dev/gpiochip%d", gpiochip);  // 将格式化的字符串安全地写入到指定大小的缓冲区buf中
    int fd = open(path, O_RDONLY);                              // 打开GPIO控制器设备文件
    if (fd < 0) return -1;

    struct gpioevent_request event_req = {0};
    event_req.lineoffset = 0;
    event_req.handleflags = GPIOHANDLE_REQUEST_INPUT;           // 请求标志，指定 GPIO 引脚的模式，如 GPIOHANDLE_REQUEST_OUTPUT 表示输出模式。
    event_req.eventflags = eventflags;                          // 事件标志，用于指定要监听的事件类型
    strcpy(event_req.consumer_label, "gpio_input");             // 请求者标签，一个字符串，用于标识请求 GPIO 引脚的应用程序

    if (ioctl(fd, GPIO_GET_LINEEVENT_IOCTL, &event_req) < 0) {  // 调用ioctl函数请求GPIO事件
        close(fd);
        return -1;
    }

    gpio_info_t *g = &gpios[gpio_count++];
    g->gpiochip = gpiochip;                     // 记录GPIO控制器编号
    g->fd_in = event_req.fd;                    // 保存输入文件描述符
    g->fd_out = -1; // 未设置为输出
    g->callback = cb;                           // 保存回调函数
    g->user_data = user_data;                   // 保存用户数据
    g->valid = 1;                               // 标记为有效

    pthread_create(&g->thread, NULL, gpio_thread_func, g);        // 创建线程以处理GPIO事件
    close(fd);
    return 0;
}


/* 
int gpio_set_output(int gpiochip, int default_value)            // GPIO输出,用户方式,不可用,原因未知
{
    char path[32];
    snprintf(path, sizeof(path), "/dev/gpiochip%d", gpiochip);
    int fd = open(path, O_RDWR);
    if (fd < 0) return -1;

    struct gpiohandle_request req = {0};
    req.lineoffsets[0] = 0;
    req.flags = GPIOHANDLE_REQUEST_OUTPUT;
    req.lines = 1;
    req.default_values[0] = default_value;
    strcpy(req.consumer_label, "gpio_output");

    if (ioctl(fd, GPIO_GET_LINEHANDLE_IOCTL, &req) < 0) {
        close(fd);
        return -1;
    }
    usleep(5000);
    printf("[set] gpiochip%d output, fd=%d, request_fd=%d\n", gpiochip, fd, req.fd);
    usleep(5000);
    // 查找或创建记录
    gpio_info_t *g = NULL;
    for (int i = 0; i < gpio_count; i++) {
        if (gpios[i].gpiochip == gpiochip && gpios[i].valid) {
            g = &gpios[i];
            break;
        }
    }
    if (!g && gpio_count < MAX_GPIOS) {
        g = &gpios[gpio_count++];
        g->gpiochip = gpiochip;
        g->fd_in = -1;
    }

    g->valid = 1;
    g->fd_out = req.fd;
    g->out_data.values[0] = default_value;
    close(fd);
    return 0;
}

int gpio_write_output(int gpiochip, int value)
{
    for (int i = 0; i < gpio_count; i++) {
        if (gpios[i].gpiochip == gpiochip && gpios[i].fd_out >= 0 && gpios[i].valid) {
            gpios[i].out_data.values[0] = value;
            printf("set gpio%d %d ,fd_out:%d\n",gpios[i].gpiochip,gpios[i].out_data.values[0],gpios[i].fd_out);
            int ret=ioctl(gpios[i].fd_out, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &gpios[i].out_data);
            printf("ret:%d\n",ret);
            return ret;
        }
    }
    return -1;
}
 */

// int gpio_set_output_sysfs(int gpio_number, int default_value)            //GPIO输出,sysfs方式,可用
// {
//     char path[64];
//     FILE *fp;

//     // 导出 GPIO
//     fp = fopen("/sys/class/gpio/export", "w");
//     if (!fp) {
//         perror("export");
//         return -1;
//     }
//     fprintf(fp, "%d", gpio_number);
//     fclose(fp);
//     usleep(10000); // 等待系统创建目录

//     // 设置方向为 out
//     snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/direction", gpio_number);
//     fp = fopen(path, "w");
//     if (!fp) {
//         perror("direction");
//         return -1;
//     }
//     fprintf(fp, "out");
//     fclose(fp);

//     // 设置默认输出电平
//     return gpio_write_output_sysfs(gpio_number, default_value);
// }

// int gpio_write_output_sysfs(int gpio_number, int value)
// {
//     char path[64];
//     snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/value", gpio_number);

//     FILE *fp = fopen(path, "w");
//     if (!fp) {
//         perror("value");
//         return -1;
//     }
//     fprintf(fp, "%d", value ? 1 : 0);
//     fclose(fp);
//     return 0;
// }


static void key_callback(int gpiochip, void *user_data){                // 按键回调函数
    uint8_t wbclean[3] = {0xFF, 0xFF, 0xFF};

    if (user_data) {
        printf("key_Pressed (gpiochip%d, %s)\n", gpiochip, (char*)user_data);
    } else {
        printf("key_Pressed (gpiochip%d)\n", gpiochip);
    }

    // 这里可以添加具体的按键处理逻辑
    switch(gpiochip) {
        case WB_KEY:
            uart_send_cmd(1,wbclean,3);                    // 恢复初始状态，不然颜色会越来越偏
            usleep(100000);
            msg_send_cmd(MSG_CMD_WBCTRL);                   // 发送白平衡命令
            break;
        case IMG_FREEZE:
            msg_send_cmd(MSG_CMD_FREEZE);
            break;
        case IMG_CAPTURE:
            // 检查拍照功能是否启用
            if (capture_and_record_enabled == FUNC_DISABLED) {
                msg_append("未创建ID,图片保存失败!");
                return;
            }
            msg_send_cmd_with_data(MSG_CMD_DUMPPIC, folder_name_ID ,sizeof(folder_name_ID)); // 发送拍照命令，传递当前患者ID
            break;
        case VID_RECORD:
            // 检查录像功能是否启用
            if (capture_and_record_enabled == FUNC_DISABLED) {
                msg_append("未创建ID,录像失败!");
                return;
            }
            if (recording_state == RECORDING_STATE_STOPPED) {
                printf("Start recording...\n");
                recording_state = RECORDING_STATE_RECORDING;
                msg_send_cmd_with_data(MSG_CMD_STARTREC, folder_name_ID, sizeof(folder_name_ID));    // 发送开始录像命令，传递当前患者ID
                start_record_blink();
            } else {
                printf("Stop recording...\n");
                recording_state = RECORDING_STATE_STOPPED;
                msg_send_cmd(MSG_CMD_STOPREC);  // 发送停止录像命令
                stop_record_blink();
            }
            break;
        case INC_LED:
        case DEC_LED:
            ui_post_led_key(gpiochip == INC_LED);
            break;
        default:
            return;
    }
}

void gpio_user_init(){                                                   // GPIO初始化
    memset(gpios, 0, sizeof(gpios));
    gpio_count = 0;
    usleep(100000);

    // 检查每个GPIO初始化的结果
    if(gpio_add_input(WB_KEY, key_callback, GPIOEVENT_REQUEST_RISING_EDGE, "WB_KEY") < 0) {
        printf("Failed to init WB_KEY\n");
        return;
    }
    if(gpio_add_input(IMG_FREEZE, key_callback, GPIOEVENT_REQUEST_FALLING_EDGE, "IMG_FREEZE") < 0) {
        printf("Failed to init IMG_FREEZE\n");
        return;
    }
    if(gpio_add_input(IMG_CAPTURE, key_callback, GPIOEVENT_REQUEST_FALLING_EDGE, "IMG_CAPTURE") < 0) {
        printf("Failed to init IMG_CAPTURE\n");
        return;
    }
    if(gpio_add_input(VID_RECORD, key_callback, GPIOEVENT_REQUEST_FALLING_EDGE, "VID_RECORD") < 0) {
        printf("Failed to init VID_RECORD\n");
        return;
    }
    if(gpio_add_input(INC_LED, key_callback, GPIOEVENT_REQUEST_FALLING_EDGE, "INC_LED") < 0) {
        printf("Failed to init INC_LED\n");
        return;
    }
    if(gpio_add_input(DEC_LED, key_callback, GPIOEVENT_REQUEST_FALLING_EDGE, "DEC_LED") < 0) {
        printf("Failed to init DEC_LED\n");
        return;
    }

    printf("GPIO init success:%d\n", gpio_count);
}

void gpio_deinit()                                                       // 取消并断开GPIO线程
{
    for (int i = 0; i < gpio_count; ++i) {
        if (gpios[i].fd_in >= 0) {
            close(gpios[i].fd_in);
            pthread_cancel(gpios[i].thread);
            pthread_join(gpios[i].thread, NULL);
        }
        if (gpios[i].fd_out >= 0) {
            close(gpios[i].fd_out);
        }
    }
}
