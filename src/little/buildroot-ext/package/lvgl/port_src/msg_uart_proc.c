#include "common_proc.h"
#include "ui/ui.h"
#include "k_ipcmsg.h"
#include "lvgl/lvgl.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <termios.h>

// ============================================ UART ============================================

static int uart_fd = -1;
static pthread_t uart_rx_thread;
static volatile int running = 0;

static void uart_handle_received(const char *data, uint32_t len) {              // 接收处理函数
    //直接打印
    printf("[UART] Received: %.*s\n", len, data);
}

static void *uart_rx_thread_func(void *arg) {                                   // 启动接收线程
    char read_buf[128];
    char line_buf[256];          // 拼接用缓冲区
    size_t line_len = 0;

    while (running) {
        ssize_t len = read(uart_fd, read_buf, sizeof(read_buf));
        if (len > 0) {
            for (ssize_t i = 0; i < len; i++) {
                char ch = read_buf[i];

                if (ch == '\n') {
                    // 收到一整行了，处理这条数据
                    line_buf[line_len] = '\0';  // 终止符
                    uart_handle_received(line_buf, line_len);

                    // 重置行缓冲区
                    line_len = 0;
                } else {
                    if (line_len < sizeof(line_buf) - 1) {
                        line_buf[line_len++] = ch;
                    } else {
                        // 缓冲区溢出，清空重新开始
                        fprintf(stderr, "UART line buffer overflow\n");
                        line_len = 0;
                    }
                }
            }
        } else {
            usleep(10000); // 空闲等一下
        }
    }
    return NULL;
}

int uart_init() {                                                               // 初始化串口
    uart_fd = open("/dev/ttyS1", O_RDWR | O_NOCTTY | O_SYNC);                   // 可读写，非控制终端，同步输入输出
    if (uart_fd < 0) {
        perror("open uart failed");
        return -1;
    }

    struct termios tty;
    memset(&tty, 0, sizeof tty);
    if (tcgetattr(uart_fd, &tty) != 0) {
        perror("tcgetattr");
        close(uart_fd);
        uart_fd = -1;
        return -1;
    }

    // 配置串口
    cfsetospeed(&tty, B115200);                 // 波特率
    cfsetispeed(&tty, B115200);
    tty.c_cflag = (tty.c_cflag & ~CSIZE) | CS8;  // 8位
    tty.c_cflag |= (CLOCAL | CREAD);            // 打开接收
    tty.c_cflag &= ~(PARENB | PARODD);          // 无奇偶校验
    tty.c_cflag &= ~CSTOPB;                     // 1位停止位

    tty.c_iflag &= ~(IXON | IXOFF | IXANY);     // 关闭软流控
    tty.c_iflag &= ~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL);
    tty.c_lflag = 0;                            // 原始模式
    tty.c_oflag = 0;

    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 10;  // 最长阻塞 1 秒

    if (tcsetattr(uart_fd, TCSANOW, &tty) != 0) {
        perror("tcsetattr");
        close(uart_fd);
        uart_fd = -1;
        return -1;
    }

    running = 1;                                // 启动接收线程标志
    pthread_create(&uart_rx_thread, NULL, uart_rx_thread_func, NULL);
    printf("uart init success\n");
    return 0;
}

void uart_deinit() {                                                            // 关闭串口
    running = 0;
    if (uart_fd >= 0) {
        pthread_join(uart_rx_thread, NULL);
        close(uart_fd);
        uart_fd = -1;
    }
}

int uart_send(const char *data, uint32_t len) {                                 // 发送单个字符数据
    if (uart_fd < 0) return -1;
    if (write(uart_fd, data, len) != len) {
        printf("UART send failed\n");
        return -1;
    }
    return 0;
}

int uart_send_cmd(uint8_t cmd_id, const uint8_t *body, uint32_t body_len) {    // 发送自定义数据帧
    // 帧总长度 = 头(2) + ID(1) + 数据(n) + 尾(1)
    uint32_t frame_len = 2 + 1 + body_len + 1;
    
    if (body_len > 10) return -1;  // 安全性限制

    char frame[2 + 1 + 10 + 1];  // 最多支持10字节数据
    frame[0] = 0x55;
    frame[1] = 0xAA;
    frame[2] = cmd_id;

    // 拷贝 body 到 frame[3]
    memcpy(&frame[3], body, body_len);

    // 帧尾
    frame[3 + body_len] = 0x0D;

    return uart_send(frame, frame_len);
}

// ============================================ IPC Controller ============================================

// 通用IPC消息结构体
typedef struct {
    uint8_t cmd;                      // 命令类型
    int gpio;                         // 按键的GPIO编号
    int8_t  result;                   // 执行结果
    char  msg[50];                    // 消息内容
    uint32_t msg_len;                 // 消息长度
} ui_msg_t;

// 消息队列管理结构体
typedef struct {
    pthread_mutex_t mtx;               // 互斥锁，保护整个结构
    ui_msg_t *msg_q[IPC_MSG_QUEUE_MAX_COUNT];  // 循环队列缓冲区
    int head;                          // 队列头索引
    int tail;                          // 队列尾索引
    int count;                         // 当前消息数量
} mgt_msg_t;

// 前置声明
static mgt_msg_t msg_mgt;              // 全局消息队列实例
static int ipc_connect_handle = -1;         // IPC连接句柄
static pthread_t ipc_message_handle;  // IPC消息处理线程

static ui_msg_t* ui_msg_alloc(void);
static void ui_msg_free(ui_msg_t *pmsg);
static int ui_msg_put(ui_msg_t *pmsg);
static int ui_msg_get(ui_msg_t **ppmsg);
static int msg_send_data(uint32_t cmd, void *payload, uint32_t payload_len);

// -------------------- IPC消息管理 --------------------

// UI消息内存管理
static ui_msg_t* ui_msg_alloc(void)
{
    return calloc(1, sizeof(ui_msg_t));
}

static void ui_msg_free(ui_msg_t *pmsg)
{
    // 释放消息内存
    if (pmsg) {
        free(pmsg);
        pmsg = NULL;
    }
}

// 消息入队（生产者）
static int ui_msg_put(ui_msg_t *pmsg)
{
    int ret = 0;

    pthread_mutex_lock(&msg_mgt.mtx);  // 加锁保护

    if (msg_mgt.count >= IPC_MSG_QUEUE_MAX_COUNT) {
        printf("%s: message queue overflow\n", __func__);
        ui_msg_free(pmsg);            // 队列满，释放消息
        ret = -1;
    } else {
        // 添加消息到队列
        msg_mgt.msg_q[msg_mgt.tail] = pmsg;
        msg_mgt.tail = (msg_mgt.tail + 1) % IPC_MSG_QUEUE_MAX_COUNT;
        msg_mgt.count++;
    }

    pthread_mutex_unlock(&msg_mgt.mtx);  // 解锁
    return ret;
}

// 消息出队（消费者）
static int ui_msg_get(ui_msg_t **ppmsg)
{
    int ret = 0;

    pthread_mutex_lock(&msg_mgt.mtx);  // 加锁保护

    if (msg_mgt.count == 0) {
        ret = -1;  // 队列空
    } else {
        // 从队列取出消息
        *ppmsg = msg_mgt.msg_q[msg_mgt.head];
        msg_mgt.head = (msg_mgt.head + 1) % IPC_MSG_QUEUE_MAX_COUNT;
        msg_mgt.count--;
    }

    pthread_mutex_unlock(&msg_mgt.mtx);  // 解锁
    return ret;
}

// -------------------- IPC消息处理 --------------------

static int common_msg_proc_helper(uint32_t cmd, int8_t *pdata, uint32_t len)    // 通用消息处理辅助函数：将IPC消息包装后放入消息队列
{
    // 分配消息内存
    ui_msg_t *pmsg = ui_msg_alloc();
    if (!pmsg) {
        printf("%s: memory allocation failed\n", __func__);
        return -1;
    }

    // 填充消息内容
    pmsg->cmd = cmd;
    if (pdata != NULL && len > 0) {
        // 安全拷贝消息数据，防止缓冲区溢出
        int copy_len = (len < sizeof(pmsg->msg) - 1) ? len : sizeof(pmsg->msg) - 1;
        strncpy(pmsg->msg, (const char *)pdata, copy_len);
        pmsg->msg[copy_len] = '\0';
    } else {
        pmsg->msg[0] = '\0';
    }
    pmsg->result = 0;
    pmsg->msg_len = len;

    // 放入消息队列
    return ui_msg_put(pmsg);
}

// GPIO线程只发送按键编号，界面和指示灯由主线程更新。
int ui_post_gpio_key(int gpio)
{
    ui_msg_t *pmsg = ui_msg_alloc();
    if (pmsg == NULL) {
        return -1;
    }
    pmsg->cmd = UI_CMD_GPIO_KEY;
    pmsg->gpio = gpio;
    return ui_msg_put(pmsg);
}

static void msg_recv(int handle, k_ipcmsg_message_t *msg)       // IPC消息接收回调函数：根据命令类型进行分发处理
{
    if (msg == NULL) {
        printf("%s: received NULL message\n", __func__);
        return;
    }

    printf("[IPC] Received command: %u, length: %u, content:\n", msg->u32CMD, msg->u32BodyLen);   // 收到命令：msg_cmd_e共用体编号，字节：u32BodyLen，内容：

    // 根据命令类型进行处理
    switch (msg->u32CMD) {
        case MSG_CMD_SENDMSG_RESULT:    // 处理接收到的发送消息结果
            common_msg_proc_helper(UI_CMD_SENDMSG_RESULT, (int8_t *)(msg->pBody),msg->u32BodyLen);      // 这些消息放入队列等待处理
            break;
        case MSG_CMD_STARTREC_RESULT:     // 处理接收到的开始录像结果
            common_msg_proc_helper(UI_CMD_STARTREC_RESULT, (int8_t *)(msg->pBody),msg->u32BodyLen);
            break;
        case MSG_CMD_STOPREC_RESULT:      // 处理接收到的停止录像结果
            common_msg_proc_helper(UI_CMD_STOPREC_RESULT, (int8_t *)(msg->pBody),msg->u32BodyLen);
            break;
        case MSG_CMD_DUMPPIC_RESULT:      // 处理接收到的拍照结果
            common_msg_proc_helper(UI_CMD_DUMPPIC_RESULT, (int8_t *)(msg->pBody),msg->u32BodyLen);
            break;
        case MSG_CMD_WBCTRL_RESULT:{     // 白平衡控制结果（特殊处理）
            uint8_t* pData = (uint8_t*)msg->pBody;
            uart_send_cmd(1, pData, msg->u32BodyLen);   // 直接发送二进制数据
            printf("wb_parm:R:%d G:%d  B:%d ,len:%d\n", pData[0], pData[1], pData[2], msg->u32BodyLen);
            common_msg_proc_helper(UI_CMD_WBCTRL_RESULT, (int8_t *)"白平衡已完成!", strlen("白平衡已完成!"));
            break;
        }
        case MSG_CMD_FREEZE_RESULT:     // 处理接收到的冻结结果
            printf("%s\n",(char*)msg->pBody);
            break;
        case MSG_CMD_ERROR:             // 错误消息
            common_msg_proc_helper(UI_CMD_ERROR, (int8_t *)(msg->pBody), msg->u32BodyLen);
            break;
        default:
            printf("%s: unknown command 0x%08X\n", __func__, msg->u32CMD);
            break;
    }
}

static void* thread_ipcmsg(void* arg)              // IPC连接线程函数：独立线程，负责连接IPC服务
{
    int handle;
    int fd = -1;
    int retry_count = 0;
    const int max_retries = 100;  // 最大重试次数

    printf("[IPC] Connecting to IPCMSG service...\n");
    
    // 等待IPC设备就绪
    while (retry_count < max_retries) {
        fd = open("/dev/ipcm_user", O_RDWR);
        if (fd < 0) {
            if (retry_count % 10 == 0) {
                printf(".");  // 每10次重试打印一个点
            }
            usleep(10 * 1000);  // 等待10ms
            retry_count++;
        } else {
            close(fd);
            break;
        }
    }

    if (retry_count >= max_retries) {
        printf("\n[IPC] Failed to open IPC device after %d retries\n", max_retries);
        return NULL;
    }

    printf("\n[IPC] IPC device ready, establishing connection...\n");
    
    // 连接IPC服务
    if (kd_ipcmsg_connect(&handle, IPC_MSG, msg_recv)) {
        printf("[IPC] Connection failed\n");
        return NULL;
    } else {
        printf("[IPC] Connection successful, handle: %d\n", handle);
    }

    ipc_connect_handle = handle;  // 保存连接句柄
    kd_ipcmsg_run(ipc_connect_handle);  // 运行IPC消息循环（阻塞）
    
    return NULL;
}

// -------------------- 对外接口 --------------------

int msg_proc_init(void)                                      // 初始化整个消息处理系统
{
    int ret = 0;
    
    printf("[MSG] Initializing message processing system...\n");
    
    // 1. 初始化消息队列互斥锁
    pthread_mutex_init(&msg_mgt.mtx, NULL);
    msg_mgt.head = 0;
    msg_mgt.tail = 0;
    msg_mgt.count = 0;

    // 2. 配置IPC连接属性
    k_ipcmsg_connect_t stConnectAttr;
    stConnectAttr.u32RemoteId = 1;     // 远程核ID
    stConnectAttr.u32Port = 101;       // 端口号
    stConnectAttr.u32Priority = 0;     // 优先级

    // 3. 添加IPC服务
    ret = kd_ipcmsg_add_service(IPC_MSG, &stConnectAttr);      // 此处的服务器名称IPC_MSG必须与大核端保持一致
    if (ret != 0) {
        printf("[MSG] Failed to add IPC service, error: %d\n", ret);
        return -1;
    }

    // 4. 创建高优先级线程处理IPC消息
    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);

    // 设置线程调度策略为实时轮转(RR)
    int max_prio = sched_get_priority_max(SCHED_RR);
    struct sched_param sp = { .sched_priority = max_prio };
    pthread_attr_setschedpolicy(&attr, SCHED_RR);         // 实时调度策略
    pthread_attr_setschedparam(&attr, &sp);              // 最高优先级
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);  // 分离线程

    // 创建IPC连接线程
    ret = pthread_create(&tid, &attr, thread_ipcmsg, NULL);
    if (ret != 0) {
        printf("[MSG] Failed to create IPC thread, error: %d\n", ret);
        return -1;
    }
    pthread_attr_destroy(&attr);

    ipc_message_handle = tid;  // 保存线程句柄

    printf("[MSG] Initialization completed successfully\n");
    return 0;
}

void msg_deinit(){                                           // 断开 IPC 连接，释放资源
    if (kd_ipcmsg_is_connect(ipc_connect_handle)) {
        kd_ipcmsg_disconnect(ipc_connect_handle);
        pthread_cancel(ipc_message_handle);
        pthread_join(ipc_message_handle, NULL);
        kd_ipcmsg_del_service(IPC_MSG);
    }
}

static int msg_send_data(uint32_t cmd, void *payload, uint32_t payload_len)     // IPC消息发送函数：发送消息到其他核
{
    // 检查连接状态
    if (ipc_connect_handle < 0) {
        printf("[IPC] Not connected, cannot send message\n");
        return -1;
    }

    // 创建IPC消息
    k_ipcmsg_message_t *pReq = kd_ipcmsg_create_message(3, cmd, payload, payload_len);
    if (!pReq) {
        printf("[IPC] Failed to create message\n");
        return -1;
    }

    // 发送消息
    int ret = kd_ipcmsg_send_only(ipc_connect_handle, pReq);
    kd_ipcmsg_destroy_message(pReq);  // 销毁消息

    if (ret != 0) return -1;
    printf("[IPC] Sent command: %u\n", cmd);   // 发送命令：msg_cmd_e共用体编号
    return 0;
}

int msg_send_cmd(uint32_t cmd)                               // 发送不带数据的命令
{
    char tmp = 0;  // 空数据占位符
    return msg_send_data(cmd, &tmp, 1);  // 发送1字节空数据
}

int msg_send_cmd_with_data(uint32_t cmd, void *payload, uint32_t payload_len)   // 发送带数据的命令
{
    // return msg_send_data(cmd, payload, payload_len + 1);
    return msg_send_data(cmd, payload, payload_len);
}

int ui_msg_proc(void)                                        // 处理并显示队列中的消息
{
    int ret;
    ui_msg_t *pmsg = NULL;

    // 从队列获取消息
    ret = ui_msg_get(&pmsg);
    if (ret != 0 || !pmsg) {
        return -1;  // 队列空或无消息
    }

    // 根据消息命令类型进行处理
    switch (pmsg->cmd) {
        case UI_CMD_GPIO_KEY:
            gpio_key_pressed(pmsg->gpio);
            ui_msg_free(pmsg);
            return 0;
        case UI_CMD_SENDMSG_RESULT:   // 发送消息结果
            printf("%s\n",pmsg->msg);
            break;
        case UI_CMD_STARTREC_RESULT:
            record_result(pmsg->cmd);  // 开始录像结果
            printf("%s\n",pmsg->msg);
            break;
        case UI_CMD_STOPREC_RESULT:
            record_result(pmsg->cmd);   // 停止录像结果
            printf("%s\n",pmsg->msg);
            break;
        case UI_CMD_DUMPPIC_RESULT:   // 拍照结果
            printf("%s\n",pmsg->msg);
            break;
        case UI_CMD_WBCTRL_RESULT:   // 白平衡结果
            printf("%s\n",pmsg->msg);
            break;
        case UI_CMD_ERROR:
            record_result(pmsg->cmd);            // 错误消息
            printf("[MSG] Command: 0x%08X, Result: %s\n", pmsg->cmd, pmsg->msg);
            break;
        default:
            printf("[MSG] Unknown command: 0x%08X, Message: %s\n", pmsg->cmd, pmsg->msg);
            break;
    }
    msg_append(pmsg->msg);
    
    // 释放消息内存
    ui_msg_free(pmsg);
    return 0;
}
