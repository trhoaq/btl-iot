# Backend kết nối EMQX Cloud

Luồng hiện tại: ESP hoặc trình mô phỏng → EMQX qua MQTT/TLS → service Telemetry → PostgreSQL → web. Service Device dùng cùng EMQX để gửi cấu hình xuống thiết bị. Cloudflare Tunnel chỉ đưa web ra Internet.

## Cấu hình đã lưu

`local-data/mqtt.json` chứa địa chỉ, cổng, tài khoản MQTT và tiền tố client ID riêng của backend. File này được Git bỏ qua; không chia sẻ hay commit. Cấu hình được nhập từ `main/device_config.h` bằng:

```powershell
.\build\local-runtime\Scripts\python.exe scripts\local_web.py use-emqx
```

Lệnh chỉ tạo file nếu chưa có, tránh ghi đè cấu hình đã sửa. MQTT dùng TLS và xác minh chứng chỉ/tên máy chủ; mặc định cổng 8883. SNI là hostname EMQX, không phải số cổng.

Khi `mqtt.json` tồn tại, `start-web.ps1` dùng EMQX và không chạy aMQTT nội bộ. Sau khi sửa file, dừng rồi bật lại hệ thống. Có thể khai báo tài khoản riêng theo vai trò trong đối tượng `accounts`, với các khóa `telemetry`, `device`, `demo`, mỗi khóa chứa `username` và `password`. Nếu không khai báo, dùng tài khoản chung đã nhập.

## Topic và quyền

| Client | Publish | Subscribe |
|---|---|---|
| Telemetry | — | `weathernet/v3/nodes/+/telemetry` |
| Device | `weathernet/v3/nodes/+/config/desired` | `weathernet/v3/nodes/+/config/reported` |
| ESP có ID `<node>` | `weathernet/v3/nodes/<node>/telemetry`, `weathernet/v3/nodes/<node>/config/reported` | `weathernet/v3/nodes/<node>/config/desired` |

Sử dụng QoS 2. Client ID của service có tiền tố riêng, không trùng ID ESP. Backend subscribe trực tiếp nên không cần HTTP Connector/Rule đưa dữ liệu về máy tính.

Firmware gateway mới dùng JSON v3 gồm `version: 1`, `node_id`, `id` dạng `16-hex-8-hex`, `sampled_at` theo Unix milliseconds và `data` chứa các giá trị số/null. Firmware cũ gửi Base64 vào `weather/supermini/uart` không tự tương thích với backend này. Việc kết nối backend không đồng nghĩa đã nạp firmware mới hoặc kiểm thử ESP thật.

## Kiểm tra

```powershell
Invoke-RestMethod http://127.0.0.1:8001/health
Invoke-RestMethod http://127.0.0.1:8002/health
.\build\local-runtime\Scripts\python.exe scripts\local_web.py demo --seconds 300
```

Cả hai health endpoint cần có `mqtt.connected=true` và `mqtt.subscribed=true`. Script demo gửi trạm `demo_hanoi_001` qua EMQX, giữ nhãn dữ liệu mô phỏng. Quan sát số đo và thời gian mới trên web để kiểm tra toàn bộ luồng, không chỉ dựa vào thông báo publish thành công.

Log nằm ở `local-data/telemetry.log`, `local-data/device.log`. Nếu xác thực thành công nhưng không nhận dữ liệu, kiểm tra Authorization theo username hoặc client ID trong EMQX, đúng topic và định dạng bản tin. Không cần tắt TLS hay mở port router.
