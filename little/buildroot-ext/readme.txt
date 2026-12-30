为了小核自启动后可以Ctrl+C，将小核启动后的登录步骤跳过，进行了如下代码的修改；后来发现不需要跳过登录步骤就可以Ctrl+C，故注释掉了修改的内容。

修改文件：k230_evb_defconfig
/home/ubuntu/k230_sdk/src/little/buildroot-ext/configs

新增文件：autologin
/home/ubuntu/k230_sdk/src/little/buildroot-ext/board/canaan/k230/autologin_overlay/sbin
