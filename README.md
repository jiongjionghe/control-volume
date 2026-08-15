# Control Volume

基于 ESP32-WROOM-32F、旋转编码器和 128×64 OLED 的蓝牙音量控制器。设备通过标准 BLE HID Consumer Control 与电脑连接，无需安装配套应用。

## 功能

- 旋转编码器调整系统音量
- 短按旋钮切换静音/解除静音
- 双击旋钮切换到下一曲，连续点击三次切换到上一曲
- 长按旋钮 3 秒清除蓝牙配对记录
- OLED 显示蓝牙状态、估算音量和静音状态
- OLED 主页面提供大号音量百分比、进度条和反白状态标签
- 设置页面支持亮度、自动息屏、旋钮方向和音量步进
- 蓝牙断开后自动重新广播
- 蓝牙状态明确显示等待配对、已连接、断线重连和配对清除

> OLED 音量为设备根据旋钮操作维护的估算值。标准 BLE HID 无法读取电脑的实际音量、CPU、内存或电池数据。

## 硬件与接线

| 模块 | 引脚 | ESP32 GPIO |
| --- | --- | --- |
| 旋转编码器 | A / S1 | GPIO32 |
| 旋转编码器 | B / S2 | GPIO33 |
| 旋转编码器 | KEY | GPIO25 |
| OLED SSD1306 | SDA | GPIO21 |
| OLED SSD1306 | SCL | GPIO22 |
| OLED SSD1306 | VCC | 3.3V |
| OLED SSD1306 | GND | GND |

OLED 规格为 128×64、I²C 地址 `0x3C`。编码器输入使用 ESP32 内部上拉。

## 构建与烧录

项目使用 ESP-IDF 5.5，可通过 PlatformIO 构建：

```bash
pio run
pio run -t upload
pio device monitor -b 115200
```

如果 PlatformIO 无法自动识别串口，可指定端口：

```bash
pio run -t upload --upload-port /dev/cu.wchusbserialXXXX
```

也可在已配置 ESP-IDF 的环境中运行：

```bash
idf.py set-target esp32
idf.py build
idf.py flash monitor
```

## 蓝牙配对与使用

1. ESP32 启动后，OLED 显示 `BLE:PAIRING`。
2. 打开电脑蓝牙设置并连接 `VolumeESP32`。
3. OLED 显示 `BLE:ON` 后即可旋转调音；单击切换静音，双击下一曲，三击上一曲。
4. 长按旋钮约 1.5 秒进入设置页面，旋转选择项目，短按修改，长按保存并返回。
5. 设置页包含：四档亮度、关闭/15/30/60/120 秒自动息屏、旋钮方向、1–4 档音量步进及清除配对。
6. 清除配对后，在电脑端删除旧设备并重新搜索。

主页面蓝牙提示：`BLE:WAIT` 表示等待配对，`BLE:ON` 表示已连接，`BLE:RETRY` 表示断线后正在重新广播，`BLE:CLEAR` 表示配对记录已清除。

## 目录结构

```text
main/main.c          BLE HID、旋钮和任务逻辑
main/ssd1306.*       OLED 驱动与绘制
main/esp_hid_gap.*   BLE GAP、广播和配对辅助代码
sdkconfig.defaults   ESP-IDF 默认配置
platformio.ini       PlatformIO 构建配置
```

## 许可证

本项目暂未指定开源许可证。复用或发布前请先联系仓库维护者。
