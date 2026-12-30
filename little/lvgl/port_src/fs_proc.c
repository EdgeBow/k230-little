#include "common_proc.h"
#include "ui/ui.h"

#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <dirent.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

int dir_counter = 0;                                                // 患者ID计数器
char folder_name_ID[MAX_FOLDER_NAME_SIZE];                           // 病患文件夹名称
char folder_path_ID[MAX_FOLDER_PATH_SIZE];                           // 患者文件目录路径

int mkdir_p(const char *path) {
    char tmp_path[MAX_PATH_SIZE];
    size_t len;
    
    // 复制路径到临时缓冲区
    snprintf(tmp_path, sizeof(tmp_path), "%s", path);
    len = strlen(tmp_path);
    
    // 去除末尾的斜杠
    if (len > 0 && tmp_path[len - 1] == '/') {
        tmp_path[len - 1] = '\0';
        len--;
    }
    
    // 逐级创建目录
    for (char *p = tmp_path + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';  // 临时截断路径
            
            // 创建子目录，如果已存在则忽略EEXIST错误
            if (mkdir(tmp_path, 0777) != 0 && errno != EEXIST) {
                printf("创建目录失败: %s, 错误: %s\n", tmp_path, strerror(errno));
                return -1;
            }
            
            *p = '/';  // 恢复斜杠
        }
    }
    
    // 创建最终目录
    if (mkdir(tmp_path, 0777) != 0 && errno != EEXIST) {
        printf("创建最终目录失败: %s, 错误: %s\n", tmp_path, strerror(errno));
        return -1;
    }
    
    return 0;
}

static int get_max_dir_seq(const char *target_dir) {             // 获取目录最大序号
    DIR *dir;
    struct dirent *entry;
    int max_seq = 0;
    int current_seq;
    
    // 打开目录
    dir = opendir(target_dir);
    if (dir == NULL) {
        // 目录不存在（首次运行时可能没有这个目录）
        if (errno == ENOENT) {
            return 0;  // 正常情况，不是错误
        }
        printf("[错误] 无法打开目录 %s: %s\n", target_dir, strerror(errno));
        return -1;
    }
    
    // 遍历目录中的所有条目
    while ((entry = readdir(dir)) != NULL) {
        // 跳过"."和".."目录
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        
        // 检查是否是三位数字格式的目录名，sscanf如果匹配成功会返回1，表示成功读取了一个整数
        if (sscanf(entry->d_name, "%03d", &current_seq) == 1) {
            if (current_seq > max_seq) {
                max_seq = current_seq;
            }
        }
    }
    
    // 关闭目录
    if (closedir(dir) != 0) {
        printf("[警告] 关闭目录失败: %s\n", strerror(errno));
    }
    
    return max_seq;
}

// char *get_patient_ID(void) {                              // 获取当前病人ID
//     // 查找最后一个斜杠的位置
//     char *last_slash = strrchr(folder_path_ID, '/');
    
//     // 如果找到斜杠且斜杠后面还有字符
//     if (last_slash != NULL && *(last_slash + 1) != '\0') {
//         // 获取患者ID（斜杠后面的部分）
//         char *patient_id = last_slash + 1;
        
//         // 在UI中显示患者ID
//         if (ui_TextArea1 != NULL) {
//             lv_textarea_set_text(ui_TextArea1, patient_id);
//         } else {
//             printf("[错误] UI组件 ui_TextArea1 未初始化\n");
//             return NULL;
//         }
        
//         return patient_id;
//     }

//     printf("[错误] 无法从路径中提取患者ID: %s\n", folder_path_ID);
//     return NULL;
// }

static void scan_and_create_folder_ui() {                    // 扫描现有患者文件夹创建其UI组件
    const char *target_dir = SAVE_PATH_ROOT;
    DIR *dir;
    struct dirent *entry;
    
    // 存储找到的目录名（假设最多1000个）
    char folder_names[1000][4] = {{0}};
    int folder_count = 0;
    
    // 打开目录
    dir = opendir(target_dir);
    if (dir == NULL) {
        printf("[错误] 无法打开目录: %s\n", target_dir);
        return;
    }
    
    // 遍历目录中的所有条目
    while ((entry = readdir(dir)) != NULL && folder_count < 1000) {
        // 跳过特殊目录
        if (entry->d_name[0] == '.') {
            continue;
        }
        
        // 检查是否为三位数字格式的目录名
        int is_valid_folder = 1;
        
        // 检查名称长度是否为3
        if (strlen(entry->d_name) != 3) {
            is_valid_folder = 0;
        }
        
        // 检查每个字符是否为数字
        for (int i = 0; i < 3 && is_valid_folder; i++) {
            if (!isdigit(entry->d_name[i])) {
                is_valid_folder = 0;
                break;
            }
        }
        
        // 如果是有效的文件夹名，保存它
        if (is_valid_folder) {
            strncpy(folder_names[folder_count], entry->d_name, 3);
            folder_names[folder_count][3] = '\0';  // 确保字符串终止
            folder_count++;
        }
    }
    
    closedir(dir);
    
    // 如果目录下没有文件夹，打印初始化成功信息，直接返回
    if (folder_count == 0) {
        printf("folder ui component init success\n");
        return;
    }
    
    // printf("共找到 %d 个患者文件夹\n", folder_count);
    
    // 按数字顺序排序文件夹（冒泡排序）
    for (int i = 0; i < folder_count - 1; i++) {
        for (int j = 0; j < folder_count - i - 1; j++) {
            int num1 = atoi(folder_names[j]);
            int num2 = atoi(folder_names[j + 1]);
            
            if (num1 > num2) {
                // 交换位置
                char temp[4];
                strcpy(temp, folder_names[j]);
                strcpy(folder_names[j], folder_names[j + 1]);
                strcpy(folder_names[j + 1], temp);
            }
        }
    }
    
    // 为每个文件夹创建UI组件
    for (int i = 0; i < folder_count; i++) {
        // 创建UI组件
        if (create_ui_component_with_id(folder_names[i]) != 0) {
            printf("创建UI组件失败: %s\n", folder_names[i]);
            return;  // 出错则退出函数
        }
    }

    // 更新目录计数器为最大序号
    dir_counter = atoi(folder_names[folder_count - 1]);

    printf("folder ui component init success\n");
}

void patient_system_init() {                               // 初始化病人ID系统
    const char *target_dir = SAVE_PATH_ROOT;
    
    // 使用 mkdir_p 函数递归创建目录
    if (mkdir_p(target_dir) != 0) {
        printf("[错误] 创建目录 %s 失败\n", target_dir);
        return;  // 出错，不打印成功信息
    }

    // 获取当前已存在的最大目录序号
    dir_counter = get_max_dir_seq(target_dir);
    if (dir_counter < 0) {
        printf("[错误] 获取目录最大序号失败\n");
        return;  // 出错，不打印成功信息
    }
    
    // 设置当前病患ID的文件夹名称（格式：001）
    snprintf(folder_name_ID, sizeof(folder_name_ID), "%03d", dir_counter);

    // 设置当前输出路径（格式：/sharefs/patient_information/001）
    int ret = snprintf(folder_path_ID, sizeof(folder_path_ID), "%s/%s", target_dir, folder_name_ID);
    if (ret < 0 || ret >= sizeof(folder_path_ID)) {
        printf("[错误] 设置输出路径失败\n");
        return;  // 出错，不打印成功信息
    }

    scan_and_create_folder_ui();

    printf("Patient ID init success\n");
}

int mount_usb(){
    mkdir("/media/usb0", 0777);                         // 创建挂载目录

    int ret = system("mount /dev/sda1 /media/usb0");    // 手动挂载U盘

    return ret;
}

int umount_usb(){
    int ret = system("umount /media/usb0");             // 卸载U盘

    return ret;
}

// int export_data(){
//     if(mount_usb()){
//         return 1;// 1表示挂载失败
//     }
//     mkdir_p(output_path);// 创建导出目录
//     char cp_command[100];
//     sprintf(cp_command, "cp %s* %s",SAVE_PATH_ROOT,output_path); // 导出数据
//     if(system(cp_command)){ // 导出数据
//         printf("export data error\n");
//         umount_usb();
//         return 2;// 2表示导出失败
//     } 
//     if(umount_usb()){
//         return 3;// 3表示卸载失败
//     }
//     printf("export data success\n");
//     return 0;// 0表示成功

// }

// int clean_data(){
//     int ret = system("rm -rf /sharefs/output/*");
//     if(ret == 0){
//         printf("clean data success\n");
//     }else{
//         printf("clean data error\n");
//     }
//     return ret;
// }

