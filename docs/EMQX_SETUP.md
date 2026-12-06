# Kết nối EMQX Cloud

Luồng hiện tại là **ESP → EMQX qua MQTT/TLS → Telemetry → PostgreSQL → web**. Backend subscribe trực tiếp, không cần HTTP Connector, webhook `/api/ingest` hay `INGEST_TOKEN`. Cloudflare Tunnel chỉ công khai web, không vận chuyển MQTT của ESP.

## Hai nơi cấu hình độc lập

| Cấu hình | Dùng cho | Khi thay đổi |
|---|---|---|
| `weather/main/device_config.h` | Wi-Fi, MQTT và ID của firmware ESP | Build rồi người dùng tự nạp lại ESP |
| `local-data/mqtt.json` | MQTT của Telemetry, Device và simulator | Dừng rồi bật lại backend |

Điền `WEATHER_MQTT_URI`, `WEATHER_MQTT_USERNAME`, `WEATHER_MQTT_PASSWORD` cục bộ. URI là `mqtts://<EMQX-hostname>:8883`. Firmware và lệnh nhập cấu hình cũng chấp nhận hostname không có scheme. TLS xác minh chứng chỉ và tên máy chủ; SNI là **hostname**, không phải `8883`.

Sau khi đã chạy `setup-local.ps1`, nhập cấu hình backend một lần:

```powershell
.\build\local-runtime\Scripts\python.exe scripts\local_web.py use-emqx
```

Lệnh tạo `local-data/mqtt.json` nếu chưa có, không ghi đè file đã tồn tại. Đây là bản sao tại thời điểm nhập: sửa `device_config.h` sau đó không tự sửa `mqtt.json`.

File MQTT có các trường `provider`, `host`, `port`, `username`, `password`, `client_prefix`. Không chia sẻ file này. Có thể thêm `accounts` với các khóa `telemetry`, `device`, `demo`, mỗi khóa chứa `username`/`password` riêng; khi không có override, dùng tài khoản chung của file. Tài khoản nào cũng cần quyền topic tương ứng trong EMQX Authorization.

Khi file tồn tại, launcher dùng EMQX và không chạy aMQTT. Chưa có file thì launcher dùng broker loopback nội bộ, không phù hợp cho ESP ở mạng ngoài.

## Topic đang dùng

| Client | Publish | Subscribe |
|---|---|---|
| ESP32-C3, ID `edge_001` | `weathernet/v3/nodes/edge_001/telemetry`, `.../config/reported` | `.../config/desired`, `.../ota/request` |
| Telemetry | Không | `weathernet/v3/nodes/+/telemetry` |
| Simulator | `weathernet/v3/nodes/demo_hanoi_001/telemetry` | Không trong lệnh demo thông thường |

Các bản tin dữ liệu dùng QoS 2. ID ESP là `WEATHER_NODE_ID`; backend tạo ID có tiền tố riêng để không tranh kết nối với ESP. Không chạy hai ESP cùng client ID.

Service Device publish retained `weathernet/v3/nodes/+/config/desired`, publish không retained `weathernet/v3/nodes/+/ota/request` và subscribe `weathernet/v3/nodes/+/config/reported`. Tài khoản MQTT của ESP subscribe desired/OTA và publish telemetry/reported. Cấp ACL đúng topic cho từng tài khoản. ESP chỉ áp dụng cấu hình sau khi đã nạp firmware mới qua USB; MQTT host/tài khoản của ESP giữ cố định.

`v3` trong đường dẫn topic là namespace; trường `version` trong payload hiện vẫn là **1**. Topic cũ `weather/supermini/uart` và envelope Base64 không tương thích với luồng hiện tại.

## Payload dữ liệu

Ví dụ cấu trúc (timestamp chỉ để minh họa; dùng script demo để gửi timestamp hiện tại):

```json
{
  "version": 1,
  "source": "esp32c3",
  "schema": "weathernet.esp.v1",
  "node_id": "edge_001",
  "id": "0123456789abcdef-00000001",
  "sampled_at": 1796400000000,
  "uptime_ms": 30000,
  "lost_count": 0,
  "config_version": 0,
  "data": {
    "wifi_rssi": -61,
    "free_heap": 120000
  }
}
```

- `node_id` khớp topic và cấu hình ESP; tối đa 23 ký tự ASCII chữ/số/`_`/`-`/`.`.
- `id` gồm 16 chữ số hex, dấu `-`, rồi 8 chữ số hex. Firmware tạo ID từ số ngẫu nhiên mỗi lần ESP khởi động và bộ đếm gửi.
- `sampled_at` là Unix milliseconds UTC khi ESP tạo bản tin sau khi có NTP.
- Bản này chỉ có chẩn đoán Wi-Fi/RAM; giá trị cảm biến sẽ được thêm vào `data` sau khi chốt phần cứng. Số hợp lệ phải hữu hạn.
- `lost_count` đang là 0, chưa phải thống kê đầy đủ mẫu mất mạng/mất điện.

Backend chống lặp theo `(node_id, id)` và từ chối cùng ID nhưng payload khác. Toàn bộ payload ESP, kể cả `schema` và các trường chẩn đoán, được giữ trong PostgreSQL và trả về qua `/api/readings` cho tài khoản xem/quản lý. `Broker confirmed QoS 2` chỉ là xác nhận EMQX, không phải phản hồi database đã lưu. Metadata tối thiểu của `edge_001` được tạo khi service Device khởi động; xem [LOCAL_WEB.md](LOCAL_WEB.md#đăng-ký-và-hiển-thị-trạm).

## Kiểm tra backend và web

```powershell
Invoke-RestMethod http://127.0.0.1:8001/health
Invoke-RestMethod http://127.0.0.1:8002/health
.\build\local-runtime\Scripts\python.exe scripts\local_web.py demo --seconds 300
```

Telemetry cần `mqtt.connected=true` và `mqtt.subscribed=true` để nhận số đo. Device có các trường tương tự cho topic cấu hình; trạng thái của Device không chứng minh ESP hỗ trợ điều khiển từ xa. Simulator đăng ký và gửi `demo_hanoi_001`; đối chiếu timestamp mới trên web để kiểm tra đường MQTT → DB → web.

Các kiểm tra trước đó đã xác nhận backend đăng nhập EMQX và nhận dữ liệu mô phỏng. Một lần thử cấu hình hai chiều cũng chỉ dùng thiết bị mô phỏng, không xác nhận firmware ESP hiện tại hỗ trợ cấu hình. Với board thật, theo dõi log và số đo của **`edge_001`**, không dùng trạng thái của trạm demo để kết luận.

## Khi chưa nhận dữ liệu

1. ESP: xem `Network status=...` và log Wi-Fi/NTP/TLS trong [FIRMWARE_SETUP.md](FIRMWARE_SETUP.md#chẩn-đoán-khi-chưa-lên-mqtt).
2. Backend: xem `local-data/telemetry.log`, `local-data/device.log` và health. Xác thực thành công chưa đủ; Authorization phải cho phép đúng topic.
3. Web: kiểm tra có trạm trong bảng `nodes`, timestamp hợp lệ và số đo không bị giới hạn 5.000 bản ghi của truy vấn lịch sử. Xem [giới hạn lịch sử](LOCAL_WEB.md#lich-su-va-trang-thai).

Giữ TLS bật, không đổi SNI thành số cổng và không mở cổng PostgreSQL/router để sửa MQTT. Thay đổi cấu hình backend không sửa firmware đã nạp trên ESP.
