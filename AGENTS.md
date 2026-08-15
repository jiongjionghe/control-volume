# Repository Guidelines

## 项目结构与模块组织

本仓库是基于 ESP-IDF 的 ESP32 蓝牙音量旋钮固件。`main/main.c` 包含 BLE HID、旋钮按键和任务调度逻辑；`main/ssd1306.c` 与头文件负责 128×64 OLED；`main/esp_hid_gap.c` 封装蓝牙 GAP 初始化和配对处理。根目录的 `CMakeLists.txt`、`platformio.ini` 和 `sdkconfig.defaults` 定义构建环境。临时依赖、生成配置及固件产物不得提交。

## 构建、测试与开发命令

- `pio run`：使用 PlatformIO 和 ESP-IDF 编译固件。
- `pio run -t upload`：编译并烧录到自动检测到的 ESP32 串口。
- `pio device monitor -b 115200`：查看启动、连接和配对日志。
- `idf.py build`：在已配置 ESP-IDF 5.5 环境中直接构建。

首次烧录前确认目标为 ESP32-WROOM-32F、Flash 为 4 MB。若自动检测失败，可临时追加 `--upload-port /dev/cu...`，不要把个人串口写入配置。

## 编码风格与命名约定

C 源码使用 4 空格缩进，函数和变量采用 `snake_case`，宏及 GPIO 常量采用 `UPPER_SNAKE_CASE`。保持任务循环可让出 CPU；毫秒延时需注意 `CONFIG_FREERTOS_HZ` 的取整。硬件引脚、HID 报告 ID 和音量范围应集中定义，避免散落的魔法数字。

## 测试指南

当前以硬件集成测试为主。提交前至少验证：OLED 正常刷新；顺时针/逆时针分别增减系统音量；短按切换静音；长按 3 秒清除配对；断开后重新广播。运行串口监视器不少于 15 秒，确认没有 watchdog、abort 或广播配置错误。

## 提交与拉取请求指南

提交标题使用简短祈使句或 Conventional Commits，例如 `fix: reverse encoder direction`。每个提交聚焦一个变更。PR 应说明硬件版本、GPIO 连接、已测试的操作系统与验证结果；涉及 OLED 布局时附照片，涉及 BLE 行为时附关键串口日志。禁止提交凭据、本机绝对路径、构建缓存或生成的 `sdkconfig.*`。
