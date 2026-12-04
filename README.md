# HID 桥固件（云编译）

ESP32-S3-WROOM-1-N16R8（16MB Flash + 8MB PSRAM）的 HID 桥固件：BLE HID（键盘 + 鼠标，设备名 `HID-Bridge-Test`）+ WiFi STA + 板载 Web 控制台。连上板子所在 WiFi 后，浏览器打开 `http://<板子IP>/` 即可用网页控制键鼠，无需本地代理。

## 目录结构

- `src/`：固件源码（main.cpp / console_html.h / minboot.cpp / probe.cpp）
- `lib/`：BLE HID 库（BleKeyboard / BleMouse / CompositeHID / Callback / NimBLE-Arduino）
- `boards/`：板型 JSON
- `platformio.ini`、`partitions_test.csv`：PlatformIO 工程配置
- `.github/workflows/build.yml`：云编译工作流

## 编译

GitHub Actions → **Build HID bridge firmware**（`.github/workflows/build.yml`）→ **Run workflow**。

两个可填参数，烧进固件：

- `wifi_ssid`：WiFi 名称
- `wifi_pwd`：WiFi 密码

留空则回退到仓库 Secrets（`WIFI_SSID` / `WIFI_PWD`）。源码里只有占位符，真实口令不进 git 历史。

编译产物：`boardtest-firmware` artifact → `merged.bin`。

运行时也能用串口 `p <ssid> <password>` 改 WiFi，写入 NVS 掉电不丢，优先于编译期的值。

## 批量端点 POST /batch（v2 性能优化）

单次 `GET /move` 每次都要新建到板子的 TCP 连接（实测 WiFi 建连约 50 ms），画一圈 72 步要约 7.8 s。`POST /batch` 把整圈位移一次发下去，板子在固件内顺序执行 HID 报告，省掉 71 次往返。

```bash
curl -X POST http://<板子IP>/batch \
  --data-urlencode 'd=0,10;3,9;6,8;...' \
  --data-urlencode 'ms=0'
# -> {"n":72,"ms":168,"gap":0}
```

- `d`：分号分隔的 `dx,dy` 位移对，最多 256 组；闭合曲线一圈净位移为 0
- `ms`：报告间延时（0–250 ms，默认 0 = 全速）
- 需要 BLE 主机已连接，否则返回 409；处理期间板子的单连接被占用，控制台轮询应暂停
- 固件版本 `FW_TAG=boardtest-v2-batch`，可用 `GET /state` 的 `fw` 字段确认是否已烧录新版

配套上位机 `中间产物/draw_heart.py --batch` 会走这个接口；旧固件返回 404 时自动回退为逐步 `/move`。

## 烧录

```bash
esptool --chip esp32s3 --port <CH343P串口> --baud 921600 write-flash 0x0 merged.bin
```

ESP32-S3 偏移：`0x0` bootloader、`0x8000` partitions、`0x10000` firmware；`merged.bin` 一次性从 `0x0` 烧入。用 CH343P UART0 口，别用原生 USB-JTAG 口（DTR/RTS 会导致复位循环）。

> ⚠️ 本仓库不设置 `WIFI_SSID` / `WIFI_PWD` Secrets，而从 `0x0` 烧 `merged.bin` 会覆盖 `0x9000` 开始的 NVS 分区（运行时保存的 Wi-Fi 口令就在那里）。**在已联网的板子上升级 v2，只烧 app 分区即可**：
> ```bash
> esptool --chip esp32s3 --port <CH343P串口> --baud 921600 write_flash 0x10000 boardtest-firmware.bin
> ```
> 这样 NVS 里已有的 Wi-Fi 配置会保留。全新板子请先用串口 `p <ssid> <password>` 配置，或在 Run workflow 时填 `wifi_ssid` / `wifi_pwd`。烧完用 `GET /state` 的 `fw` 字段确认是 `boardtest-v2-batch`。

BLE 库补丁：BleKeyboard.cpp 的认证模式从 `ESP_LE_AUTH_REQ_SC_MITM_BOND` 改为 `ESP_LE_AUTH_BOND`，避开 ESP32-S3 重启循环（issue #152）。
