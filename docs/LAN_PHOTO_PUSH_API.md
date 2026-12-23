# 局域网相册推送 API

本文档记录 2BP 相册固件在局域网 Wi-Fi 模式下的 HTTP 接口，方便 NAS、脚本或局域网服务定时推送图片到设备。

## 使用前提

设备需要先连接到局域网 Wi-Fi，然后在设备设置页打开 `局域网服务`。开启后设置页会显示设备当前局域网 IP，例如：

```text
192.168.110.238
```

后续接口都以这个 IP 为准：

```text
http://192.168.110.238
```

局域网服务打开后，浏览器访问 `http://设备IP/` 可以进入图片管理页面。NAS 或脚本也可以直接调用下面的 API。

## 图片格式要求

当前 `/upload` 接口不直接接收 JPG、PNG、WEBP 等常见图片文件，而是接收已经转换好的屏幕原始像素数据。

设备屏幕尺寸固定为：

```text
400 x 300
```

支持两种上传格式：

| format | 含义 | 文件大小 |
| --- | --- | --- |
| `1bpp` | 黑白 1 bit per pixel | `15000 bytes` |
| `bwry2bpp` 或 `2bpp` | 黑/白/黄/红四色 2 bits per pixel | `30000 bytes` |

如果从 NAS 定时推送普通图片，需要先在 NAS 侧把 JPG/PNG 转成上述 bin 格式，再调用 `/upload`。

## 快速检查服务状态

```bash
curl "http://192.168.110.238/status"
```

成功返回示例：

```json
{
  "status": "ready",
  "mode": "lan",
  "ip": "192.168.110.238",
  "url": "http://192.168.110.238/"
}
```

其中 `mode=lan` 表示当前是局域网 HTTP 服务；`mode=ap` 表示热点传图模式。

## 上传图片

上传 2BP 四色图片：

```bash
curl -X POST \
  "http://192.168.110.238/upload?format=bwry2bpp" \
  -H "Content-Type: application/octet-stream" \
  --data-binary "@/path/to/image_400x300_2bpp.bin"
```

上传 1BP 黑白图片：

```bash
curl -X POST \
  "http://192.168.110.238/upload?format=1bpp" \
  -H "Content-Type: application/octet-stream" \
  --data-binary "@/path/to/image_400x300_1bpp.bin"
```

成功返回示例：

```json
{
  "success": true,
  "id": "ap12345678901"
}
```

失败常见原因与错误状态码（`curl -fsS` 会在 4xx/5xx 时返回非零退出码）：

| HTTP 状态码 | 返回示例 | 说明 |
| --- | --- | --- |
| `400 Bad Request` | `{"success":false,"error":"invalid_format"}` | `format` 参数非法（仅支持省略、空值、`1bpp`、`bwry2bpp`、`2bpp`） |
| `400 Bad Request` | `{"success":false,"error":"需要400x300 2bpp四色数据"}` / `{"success":false,"error":"需要400x300 1bpp数据"}` | 请求体小于对应格式所需字节数（`15000` 或 `30000`） |
| `413 Payload Too Large` | `{"success":false,"error":"需要400x300 2bpp四色数据"}` / `{"success":false,"error":"需要400x300 1bpp数据"}` | 请求体超过对应格式所需字节数 |
| `500 Internal Server Error` | `{"success":false,"error":"保存失败"}` | 设备存储写入失败（如相册容量已满或 SPIFFS 写入错误） |

其他连接失败常见原因：设备 HTTP 服务未开启，或设备局域网 IP 发生变化。

## 查询图片列表

```bash
curl "http://192.168.110.238/photos"
```

返回示例：

```json
{
  "photos": [
    {
      "id": "ap12345678901",
      "title": "WiFi四色图片",
      "date": "2026-05-21",
      "location": "WiFi AP",
      "body": "手机 WiFi 传图 · 2 BP 四色",
      "width": 400,
      "height": 300,
      "size": 30000,
      "format": "bwry2bpp"
    }
  ]
}
```

可用字段说明：

| 字段 | 含义 |
| --- | --- |
| `id` | 图片 ID，后续读取、删除、编辑都用它 |
| `title` | 图片标题 |
| `date` | 日期字符串 |
| `location` | 地点 |
| `body` | 描述 |
| `width` / `height` | 图片尺寸 |
| `size` | 原始数据大小 |
| `format` | `1bpp` 或 `bwry2bpp` |

## 下载图片原始数据

```bash
curl \
  "http://192.168.110.238/photo?id=ap12345678901" \
  --output image.bin
```

返回内容是该图片保存时的原始 bin 数据。

## 删除图片

```bash
curl -fsS -X DELETE \
  "http://192.168.110.238/photo?id=ap12345678901"
```

成功返回（`200 OK`）：

```json
{"success":true}
```

错误响应：

| HTTP 状态码 | 返回示例 | 说明 |
| --- | --- | --- |
| `400 Bad Request` | `Missing id` | 缺少 `id` 查询参数 |
| `404 Not Found` | `{"success":false,"error":"not_found"}` | 指定的图片 ID 不存在 |
| `500 Internal Server Error` | `{"success":false,"error":"delete_failed"}` | 存储删除失败 |

## 更新图片信息

```bash
curl -fsS -X POST "http://192.168.110.238/photo/meta" \
  -H "Content-Type: application/json" \
  -d '{
    "id": "ap12345678901",
    "title": "每日照片",
    "date": "2026-05-21",
    "location": "NAS",
    "body": "NAS 每日自动推送"
  }'
```

成功返回（`200 OK`）：

```json
{"success":true}
```

错误响应：

| HTTP 状态码 | 返回示例 | 说明 |
| --- | --- | --- |
| `400 Bad Request` | `{"success":false,"error":"bad_json"}` / `{"success":false,"error":"missing_id"}` | JSON 格式非法或缺少 `id` |
| `404 Not Found` | `{"success":false,"error":"not_found"}` | 指定的图片 ID 不存在 |
| `413 Payload Too Large` | `{"success":false,"error":"payload_too_large"}` | JSON 请求体超过 2048 字节 |
| `500 Internal Server Error` | `{"success":false,"error":"save_failed"}` | 元数据保存失败 |

## 调整图片顺序

上移一位：

```bash
curl -fsS -X POST "http://192.168.110.238/photos/move" \
  -H "Content-Type: application/json" \
  -d '{"id":"ap12345678901","delta":-1}'
```

下移一位：

```bash
curl -fsS -X POST "http://192.168.110.238/photos/move" \
  -H "Content-Type: application/json" \
  -d '{"id":"ap12345678901","delta":1}'
```

成功返回（`200 OK`）：

```json
{"success":true}
```

错误响应：

| HTTP 状态码 | 返回示例 | 说明 |
| --- | --- | --- |
| `400 Bad Request` | `{"success":false,"error":"bad_json"}` / `{"success":false,"error":"missing_id"}` / `{"success":false,"error":"invalid_delta"}` | JSON 非法、缺少 `id` 或 `delta` 不是非零整数 |
| `404 Not Found` | `{"success":false,"error":"not_found"}` | 指定的图片 ID 不存在 |
| `413 Payload Too Large` | `{"success":false,"error":"payload_too_large"}` | JSON 请求体超过 2048 字节 |
| `500 Internal Server Error` | `{"success":false,"error":"move_failed"}` | 顺序调整失败（如已在边界位置或存储异常） |

## 切换设备当前展示图片

通过 `POST /photo/show` 可直接让设备切换到指定图片的大图显示：

```bash
curl -fsS -X POST "http://192.168.110.238/photo/show" \
  -H "Content-Type: application/json" \
  -d '{"id":"ap12345678901"}'
```

成功返回（`200 OK`）：

```json
{"success":true}
```

错误响应：

| HTTP 状态码 | 返回示例 | 说明 |
| --- | --- | --- |
| `400 Bad Request` | `{"success":false,"error":"bad_json"}` / `{"success":false,"error":"missing_id"}` | JSON 非法或缺少 `id` |
| `404 Not Found` | `{"success":false,"error":"not_found"}` | 指定的图片 ID 不存在或当前无法展示 |
| `413 Payload Too Large` | `{"success":false,"error":"payload_too_large"}` | JSON 请求体超过 2048 字节 |

## 设置轮播周期

查询当前轮播设置：

```bash
curl "http://192.168.110.238/settings"
```

返回示例：

```json
{
  "success": true,
  "slideshow_interval": 5,
  "service_running": true,
  "mode": "lan",
  "ip": "192.168.110.238",
  "url": "http://192.168.110.238/"
}
```

设置轮播周期：

```bash
curl -X POST "http://192.168.110.238/settings" \
  -H "Content-Type: application/json" \
  -d '{"slideshow_interval":5}'
```

关闭本地 HTTP 服务：

```bash
curl -X POST "http://192.168.110.238/settings" \
  -H "Content-Type: application/json" \
  -d '{"service_enabled":false}'
```

关闭服务、关闭 Wi-Fi 并立即进入省电模式：

```bash
curl -X POST "http://192.168.110.238/settings" \
  -H "Content-Type: application/json" \
  -d '{"service_enabled":false,"wifi_enabled":false,"sleep":true}'
```

支持值：

| 值 | 含义 |
| --- | --- |
| `0` | 关闭轮播 |
| `5` | 5 分钟 |
| `10` | 10 分钟 |
| `30` | 30 分钟 |

错误响应：

| HTTP 状态码 | 返回示例 | 说明 |
| --- | --- | --- |
| `400 Bad Request` | `{"success":false,"error":"bad_json"}` | JSON 格式非法或请求体为空 |
| `400 Bad Request` | `{"success":false,"error":"invalid_slideshow_interval"}` | `slideshow_interval` 非数字或不在 `{0, 5, 10, 30}` 内（不会写入 NVS） |
| `413 Payload Too Large` | `{"success":false,"error":"payload_too_large"}` | JSON 请求体超过 2048 字节 |

## NAS 定时任务示例

本目录提供了一个可复用转换脚本：

```text
docs/inkscreen_image_converter.js
```

它抽取自设备管理 HTML 页面中的转换算法，用于把普通图片转换为设备 `/upload` 接口需要的原始 bin。命令行模式依赖 `sharp` 解码和缩放图片：

```bash
npm install sharp
node docs/inkscreen_image_converter.js input.jpg daily_400x300_2bpp.bin bwry2bpp
```

也可以生成黑白 1BP：

```bash
node docs/inkscreen_image_converter.js input.jpg daily_400x300_1bpp.bin 1bpp
```

假设 NAS 已经生成了一个 `daily_400x300_2bpp.bin`，可以用 cron 每天推送一次：

```bash
#!/bin/sh
DEVICE="192.168.110.238"
BIN="/volume1/photo/daily_400x300_2bpp.bin"

curl -fsS -X POST \
  "http://${DEVICE}/upload?format=bwry2bpp" \
  -H "Content-Type: application/octet-stream" \
  --data-binary "@${BIN}"
```

如果希望上传后补充描述，可以先解析返回的 `id`，再调用 `/photo/meta`。例如：

```bash
#!/bin/sh
DEVICE="192.168.110.238"
BIN="/volume1/photo/daily_400x300_2bpp.bin"

RESP=$(curl -fsS -X POST \
  "http://${DEVICE}/upload?format=bwry2bpp" \
  -H "Content-Type: application/octet-stream" \
  --data-binary "@${BIN}")

ID=$(printf "%s" "$RESP" | sed -n 's/.*"id":"\([^"]*\)".*/\1/p')

if [ -n "$ID" ]; then
  TODAY=$(date +%F)
  curl -fsS -X POST "http://${DEVICE}/photo/meta" \
    -H "Content-Type: application/json" \
    -d "{\"id\":\"${ID}\",\"title\":\"每日照片\",\"date\":\"${TODAY}\",\"location\":\"NAS\",\"body\":\"NAS 自动推送\"}"
fi
```

## 推荐后续增强

目前 API 已经可以支持 NAS 定时推送，但如果要让 NAS 直接传 JPG/PNG，还需要新增一个固件端或 NAS 端转换流程。

推荐方案：

1. NAS 侧转换：在 NAS 上用脚本把 JPG/PNG 转为 `400x300 bwry2bpp bin`，再调用 `/upload`。这种方式最省设备内存。
2. 固件端新增 `/upload-image`：设备直接接收 JPG/PNG 并转换。开发更方便，但 ESP32 端内存和解码成本更高。

当前更建议使用方案 1。
