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
#include <sys/ioctl.h>
#include <glob.h>

////////////////////////////////////////////////////////////////////////////////////////////
// PWM
#define PWM_PERIOD_NS 20000        // PWM频率为50kHz，一个周期为20000纳秒

static int light_num = 0;          // 上电从0%开始
static int pwm_ready = 0;          // 0：PWM未初始化，1：PWM初始化成功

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
        if (written >= 0) {
            errno = EIO;
        }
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
 * @brief 设置LED亮度
 * @param brightness 占空比，取值为0、30、60、90
 * @return 成功返回0，失败返回-1
 */
static int pwm_set(int brightness)
{
    char buf[32];

    // 高电平时间 = 周期 × 占空比。例如30%对应20000 × 30 / 100 = 6000纳秒
    int duty_ns = PWM_PERIOD_NS * brightness / 100;
    snprintf(buf, sizeof(buf), "%d", duty_ns);

    return write_pwm_attr("duty_cycle", buf);
}

/**
 * @brief 控制PWM输出，1为开启，0为关闭
 */
void pwm_enable(int enable)
{
    if (enable == 1) {
        write_pwm_attr("enable", "1");
    } else {
        write_pwm_attr("enable", "0");
    }
}

/**
 * @brief 初始化PWM，默认频率50kHz，亮度0%
 */
void pwm_user_init(void)
{
    char buf[32];

    pwm_ready = 0;
    pwm_init();                                     // 导出PWM0通道

    // 1. 设置PWM周期，调节亮度时不需要重复设置
    snprintf(buf, sizeof(buf), "%d", PWM_PERIOD_NS);
    if (write_pwm_attr("period", buf) < 0) {
        return;
    }

    // 2. 设置初始亮度
    if (pwm_set(light_num) < 0) {
        return;
    }

    // 3. 开启PWM输出
    if (write_pwm_attr("enable", "1") < 0) {
        return;
    }

    pwm_ready = 1;
    printf("PWM init success\n");
}

////////////////////////////////////////////////////////////////////////////////////////////
// 指示灯接在GPIO和电源之间，输出0亮，输出1灭。
static const int led_pins[] = {LIGHT_LED1, LIGHT_LED2, LIGHT_LED3,
                         SCALE_LED1, SCALE_LED2, SCALE_LED3, RECORD_LED};
static int led_exported[7];

static int gpio_write_file(const char *path, const char *value)
{
    int fd = open(path, O_WRONLY);
    if (fd < 0) {
        perror(path);
        return -1;
    }

    int len = strlen(value);
    int ret = write(fd, value, len);
    close(fd);
    if (ret != len) {
        printf("GPIO write failed: %s = %s\n", path, value);
        return -1;
    }
    return 0;
}

static void led_init(void)
{
    char path[64];
    char number[8];

    for (int i = 0; i < 7; i++) {
        int gpio = led_pins[i];
        snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/direction", gpio);
        if (access(path, F_OK) != 0) {
            snprintf(number, sizeof(number), "%d", gpio);
            if (gpio_write_file("/sys/class/gpio/export", number) < 0) {
                continue;
            }
            led_exported[i] = 1;
        }
        // 设置为输出，同时给高电平，让灯默认熄灭。
        if (gpio_write_file(path, "high") < 0) {
            printf("GPIO%d LED init failed\n", gpio);
        }
    }
}

static void led_set(int gpio, int on)
{
    char path[64];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/value", gpio);
    if (on) {
        gpio_write_file(path, "0");
    } else {
        gpio_write_file(path, "1");
    }
}

static void show_brightness(void)
{
    led_set(LIGHT_LED1, light_num >= 30);
    led_set(LIGHT_LED2, light_num >= 60);
    led_set(LIGHT_LED3, light_num >= 90);
}

// GPIO32每按一次，亮度按0%、30%、60%、90%、0%循环。
static void change_brightness(void)
{
    if (pwm_ready == 0) {
        return;
    }

    int new_light = light_num + PWM_STEP;
    if (new_light > 90) {
        new_light = 0;
    }
    if (pwm_set(new_light) < 0) {
        return;
    }

    light_num = new_light;
    show_brightness();
    switch (light_num) {
        case 0:
            msg_append("LED亮度: 0");
            break;
        case 30:
            msg_append("LED亮度: 1级");
            break;
        case 60:
            msg_append("LED亮度: 2级");
            break;
        case 90:
            msg_append("LED亮度: 3级");
            break;
    }
    printf("LED亮度:%d%%\n", light_num);
}

////////////////////////////////////////////////////////////////////////////////////////////
// 缩放串口值为0～2，边框串口值为1～3，界面均显示1～3级。
static uint8_t current_ImgScale = 0;
static uint8_t current_MaskMode = 1;

static void set_image_scale(uint8_t scale)
{
    if (uart_send_cmd(8, &scale, 1) < 0) {
        printf("Image scale command failed\n");
        return;
    }
    current_ImgScale = scale;
    led_set(SCALE_LED1, 1);
    led_set(SCALE_LED2, scale >= 1);
    led_set(SCALE_LED3, scale >= 2);
    lv_spinbox_set_value(ui_Spinbox3, scale + 1);
}

static void set_mask_mode(uint8_t mode)
{
    if (uart_send_cmd(3, &mode, 1) < 0) {
        printf("Mask mode command failed\n");
        return;
    }
    current_MaskMode = mode;
    lv_spinbox_set_value(ui_Spinbox4, mode);
}

////////////////////////////////////////////////////////////////////////////////////////////
// 录像灯只根据大核返回的录像结果更新。
uint8_t recording_state = RECORDING_STATE_STOPPED;
static int record_pending = 0;
static uint32_t record_send_time = 0;

// 等待回执期间禁止重复操作。超过5秒未收到回复，允许重试。
static int waiting_for_record(void)
{
    if (record_pending && lv_tick_elaps(record_send_time) >= 5000) {
        record_pending = 0;
        printf("Record reply timeout\n");
    }
    return record_pending;
}

int record_busy(void)
{
    return recording_state == RECORDING_STATE_RECORDING || waiting_for_record();
}

void record_result(int cmd)
{
    record_pending = 0;
    if (cmd == UI_CMD_STARTREC_RESULT) {
        recording_state = RECORDING_STATE_RECORDING;
        led_set(RECORD_LED, 1);
        start_record_blink();
    } else if (cmd == UI_CMD_STOPREC_RESULT) {
        recording_state = RECORDING_STATE_STOPPED;
        led_set(RECORD_LED, 0);
        stop_record_blink();
    }
    // 收到错误消息时，保留上一次确认的录像状态。
}

static void record_key_pressed(void)
{
    if (waiting_for_record()) {
        return;
    }

    int ret;
    if (recording_state == RECORDING_STATE_RECORDING) {
        ret = msg_send_cmd(MSG_CMD_STOPREC);
    } else {
        if (capture_and_record_enabled == FUNC_DISABLED) {
            msg_append("未创建ID,录像失败!");
            return;
        }
        ret = msg_send_cmd_with_data(MSG_CMD_STARTREC, folder_name_ID, sizeof(folder_name_ID));
    }

    if (ret == 0) {
        record_send_time = lv_tick_get();
        record_pending = 1;
    } else {
        msg_append("录像命令发送失败!");
    }
}

// 等待颜色复位100毫秒，期间主线程仍可处理其他按键。
static void start_white_balance(lv_timer_t *timer)
{
    (void)timer;
    msg_send_cmd(MSG_CMD_WBCTRL);
}

// 主线程按照按键消息的先后顺序执行，避免多个线程同时操作LVGL。
void gpio_key_pressed(int gpio)
{
    uint8_t wbclean[3] = {0xFF, 0xFF, 0xFF};
    uint8_t next;

    switch (gpio) {
        case IMG_FREEZE:
            msg_send_cmd(MSG_CMD_FREEZE);
            break;
        case LED_KEY:
            change_brightness();
            break;
        case IMG_CAPTURE:
            if (capture_and_record_enabled == FUNC_DISABLED) {
                msg_append("未创建ID,图片保存失败!");
                return;
            }
            msg_send_cmd_with_data(MSG_CMD_DUMPPIC, folder_name_ID, sizeof(folder_name_ID));
            break;
        case IMG_SCALE:
            next = current_ImgScale + 1;
            if (next > 2) {
                next = 0;
            }
            set_image_scale(next);
            break;
        case MASK_MODE:
            next = current_MaskMode + 1;
            if (next > 3) {
                next = 1;
            }
            set_mask_mode(next);
            break;
        case VID_RECORD:
            record_key_pressed();
            break;
        case WB_KEY: {
            uart_send_cmd(1, wbclean, 3);
            lv_timer_t *timer = lv_timer_create(start_white_balance, 100, NULL);
            if (timer != NULL) {
                lv_timer_set_repeat_count(timer, 1);
            }
            break;
        }
    }
}

////////////////////////////////////////////////////////////////////////////////////////////
// K230每个GPIO对应一个控制器。/dev/gpiochip后面的数字由内核分配，
// 通过控制器名称匹配实际GPIO编号，避免设备树变动后按键错位。
static int open_gpio_chip(int gpio)
{
    char path[64];
    char label[32];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpiochip%d/label", gpio);
    FILE *fp = fopen(path, "r");
    if (fp == NULL) {
        perror(path);
        return -1;
    }
    int ret = fscanf(fp, "%31s", label);
    fclose(fp);
    if (ret != 1) {
        return -1;
    }

    glob_t chips = {0};
    int fd = -1;
    if (glob("/dev/gpiochip*", 0, NULL, &chips) == 0) {
        for (size_t i = 0; i < chips.gl_pathc; i++) {
            fd = open(chips.gl_pathv[i], O_RDONLY);
            if (fd < 0) continue;

            struct gpiochip_info info = {0};
            if (ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) == 0 &&
                info.lines == 1 && strcmp(info.label, label) == 0) {
                printf("GPIO%d -> %s\n", gpio, chips.gl_pathv[i]);
                break;
            }
            close(fd);
            fd = -1;
        }
    }
    globfree(&chips);
    return fd;
}

typedef struct {
    int gpio;
    int fd;
    pthread_t thread;
} gpio_key_t;

static gpio_key_t keys[7];
static int key_count = 0;

static void *gpio_thread_func(void *arg)
{
    gpio_key_t *key = arg;
    struct gpioevent_data event;
    uint64_t last_time = 0;

    while (1) {
        // 阻塞等待按键事件，每个按键独立消抖300毫秒。
        int n = read(key->fd, &event, sizeof(event));
        if (n < 0 && errno == EINTR) continue;
        if (n != sizeof(event)) break;
        if (last_time != 0 && event.timestamp - last_time < 300000000ULL) {
            continue;
        }
        last_time = event.timestamp;
        ui_post_gpio_key(key->gpio);
    }
    return NULL;
}

static void gpio_add_input(int gpio)
{
    if (key_count >= 7) return;

    int fd = open_gpio_chip(gpio);
    if (fd < 0) {
        printf("Cannot find GPIO%d\n", gpio);
        return;
    }

    struct gpioevent_request req = {0};
    req.lineoffset = 0;
    req.handleflags = GPIOHANDLE_REQUEST_INPUT;
    req.eventflags = GPIOEVENT_REQUEST_FALLING_EDGE;  // 七个按键均在按下时触发
    strcpy(req.consumer_label, "gpio_key");
    if (ioctl(fd, GPIO_GET_LINEEVENT_IOCTL, &req) < 0) {
        printf("GPIO%d event failed: %s\n", gpio, strerror(errno));
        close(fd);
        return;
    }
    close(fd);

    gpio_key_t *key = &keys[key_count];
    key->gpio = gpio;
    key->fd = req.fd;
    if (pthread_create(&key->thread, NULL, gpio_thread_func, key) != 0) {
        printf("GPIO%d thread failed\n", gpio);
        close(req.fd);
        return;
    }
    key_count++;
}

void gpio_user_init(void)
{
    led_init();
    show_brightness();
    set_image_scale(0);
    usleep(10000);
    set_mask_mode(1);

    gpio_add_input(IMG_FREEZE);
    gpio_add_input(LED_KEY);
    gpio_add_input(IMG_CAPTURE);
    gpio_add_input(IMG_SCALE);
    gpio_add_input(MASK_MODE);
    gpio_add_input(VID_RECORD);
    gpio_add_input(WB_KEY);
    printf("GPIO keys ready: %d/7\n", key_count);
}

void gpio_deinit(void)
{
    for (int i = 0; i < key_count; i++) {
        pthread_cancel(keys[i].thread);
        pthread_join(keys[i].thread, NULL);
        close(keys[i].fd);
    }
    key_count = 0;

    for (int i = 0; i < 7; i++) {
        led_set(led_pins[i], 0);
        if (led_exported[i]) {
            char number[8];
            snprintf(number, sizeof(number), "%d", led_pins[i]);
            gpio_write_file("/sys/class/gpio/unexport", number);
            led_exported[i] = 0;
        }
    }
}
