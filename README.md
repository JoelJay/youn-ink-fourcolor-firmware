# Youn Ink Four Color Firmware

面向 ZecTrix ESP32-S3 4.2 寸四色墨水屏（400×300，SSD2683）的 2bpp BWRY 电子相册固件，同时保留 1bpp 黑白屏兼容与可选的工厂测试/遗留功能开关。

## 2BP 四色图像链路

![Youn Ink Four Color 2BP BWRY architecture](README-2bp-architecture.png)

固件主界面基于 RawDraw 原生 2bpp BWRY（黑、白、黄、红）帧缓冲直接渲染（实现位于 `firmware/main/rawdraw/rawdraw.cc`），默认编译并运行三个核心页面：

- **相册（Gallery）**：缩略图浏览、全屏大图显示、定时轮播与照片删除。
- **设置（Settings）**：系统重启、轮播间隔、Wi-Fi 开关、局域网 HTTP 服务、局域网 IP、手动省电模式与固件信息。
- **传图 / 配网（APTransfer）**：设备热点（AP）传图与 Wi-Fi 配网引导页。

## 目录结构

```text
.
├── firmware/                    ESP-IDF 固件工程（RawDraw 2bpp UI、SSD2683 驱动、AP/LAN HTTP 传图、单测）
│   ├── main/                    应用入口、Kconfig.projbuild、板级驱动、RawDraw UI 与页面渲染器
│   ├── partitions/              分区表配置
│   ├── scripts/                 固件打包与辅助脚本
│   └── tests/                   可在宿主机运行的 Wi-Fi 配网回归测试
├── docs/                        局域网推图 HTTP API 文档与图像转换脚本
│   ├── LAN_PHOTO_PUSH_API.md    局域网 `/status`、`/upload`、`/photos` 接口说明
│   └── inkscreen_image_converter.js  400x300 图像转换参考脚本
├── server/                      可选的遗留 WebSocket 模拟测试脚本
│   └── mock_client.py           遗留协议测试 harness（非默认相册固件必需）
├── README-2bp-architecture.png  2BP 四色图像链路架构图
├── CONTRIBUTING.md              ESP-IDF 开发与板级调试指南
└── SECURITY.md                  安全披露说明
```

## 快速开始（ESP-IDF）

### 1. 准备 ESP-IDF 环境

安装并初始化官方 ESP-IDF（建议使用支持 ESP32-S3 的 ESP-IDF 5.x/6.x），在终端中激活环境：

```bash
# 示例：按你的 ESP-IDF 实际安装位置设置 IDF_PATH
source "$IDF_PATH/export.sh"
```

### 2. 配置并编译固件

```bash
cd firmware
idf.py set-target esp32s3
idf.py menuconfig   # 可选：查看或调整面板类型与可选功能开关
idf.py build
```

### 3. 烧录与串口日志

```bash
cd firmware
idf.py -p <PORT> flash monitor
```

Windows 环境也可参考 `firmware/build_windows.ps1`，Linux/macOS 打包脚本可参考 `firmware/build.sh`。

## Kconfig 选项

在 `idf.py menuconfig` → **Youn Ink Photo Frame** 菜单中可配置：

### 屏幕类型（`ZECTRIX_EPD_PANEL_TYPE`）

| 选项 | 默认值 | 说明 |
| --- | --- | --- |
| `CONFIG_ZECTRIX_EPD_PANEL_4COLOR_SSD2683` | 默认启用 | 4 色 BWRY SSD2683 面板，使用 `rawdraw.cc` 原生 2bpp 帧缓冲 |
| `CONFIG_ZECTRIX_EPD_PANEL_1BPP` | 可选 | 兼容旧款 1bpp 黑白墨水屏，主题层自动降级为黑白可读样式 |
| `CONFIG_ZECTRIX_EPD_4COLOR_BOOT_TEST_PATTERN` | `n` | 启动时显示黑/白/红/黄测试条纹以验证四色面板 |

### 可选遗留与工厂测试子系统（默认全部关闭）

默认相册固件仅编译核心相册、设置、AP/局域网传图模块，不链接未使用的蓝牙、音频、语音流和 MQTT/OTA 组件：

| 选项 | 默认值 | 说明 |
| --- | --- | --- |
| `CONFIG_ZECTRIX_ENABLE_LEGACY_UI_PAGES` | `n` | 启用 14 个遗留 UI 页面渲染器、`weather_api`、`holiday_fetcher`、`epd_refresh` |
| `CONFIG_ZECTRIX_ENABLE_AUDIO` | `n` | 启用 `AudioService`、ES8311 编解码器、`78__esp-opus` 以及 `FactoryTestService` 声学自检 |
| `CONFIG_ZECTRIX_ENABLE_BLE_TRANSFER` | `n` | 启用遗留 BLE 传图模块并链接 `bt` 组件 |
| `CONFIG_ZECTRIX_ENABLE_VOICE_STREAMING` | `n` | 启用遗留 `streaming/` 流水线并链接 `mqtt` 与 `esp_https_ota`（自动勾选音频与遗留 UI） |

当未启用音频或板级 `Board::GetAudioCodec()` 返回空指针时，固件会记录日志并正常进入相册首页，不会触发致命错误。如需产线工厂测试声学自检，请在 `menuconfig` 中启用 `CONFIG_ZECTRIX_ENABLE_AUDIO` 后重新编译。

## 上传照片（AP 模式与局域网 HTTP）

设备屏幕分辨率为 `400 × 300`，支持 `bwry2bpp`（30,000 字节）和 `1bpp`（15,000 字节）两种原始像素格式：

1. **AP 热点传图**：在相册页面长按 `BOOT` 键进入 AP 传图模式，使用手机或电脑连接设备热点后在浏览器打开 `http://192.168.4.1` 上传图片；再次长按 `BOOT` 键退出。
2. **局域网 HTTP 推图**：设备连接局域网 Wi-Fi 后，在设置页打开 `局域网服务` 获取设备 IP，访问 `http://<设备IP>/` 管理图片，或使用 `curl` / NAS 脚本推送：

```bash
curl "http://<设备IP>/status"
curl -X POST \
  "http://<设备IP>/upload?format=bwry2bpp" \
  -H "Content-Type: application/octet-stream" \
  --data-binary "@/path/to/image_400x300_2bpp.bin"
```

完整接口说明请见 `docs/LAN_PHOTO_PUSH_API.md`，图像转码参考实现请见 `docs/inkscreen_image_converter.js`。

## 本地回归测试

宿主机无需安装 ESP-IDF 即可运行 Wi-Fi 配网单测（详见 `firmware/tests/README.md`）：

```bash
cd firmware
c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I main/components/78__esp-wifi-connect/include \
  tests/wifi_provisioning_test.cc -o /tmp/wifi_provisioning_test
/tmp/wifi_provisioning_test
```

## 遗留测试脚本

`server/mock_client.py` 仅作为可选的遗留 WebSocket 协议测试工具保留，不参与默认相册固件的构建或运行。

## Git 提交注意

请勿提交 `firmware/build/`、`firmware/managed_components/`、`firmware/sdkconfig`、`firmware/releases/`、`.env` 或任何本地密钥与机器路径。
