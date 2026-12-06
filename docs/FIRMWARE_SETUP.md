# Firmware ESP32-C3 hiện tại

Firmware ESP-IDF ở `weather/main/gateway.cpp` chạy trực tiếp trên ESP32-C3 SuperMini. Không dùng Nano/UART. Loại cảm biến và GPIO chưa chốt; bản này chỉ gửi chẩn đoán Wi-Fi/RAM, không tạo số đo môi trường.

## Cấu hình và nạp lần đầu

Sao chép `weather/main/device_config.example.h` thành `weather/main/device_config.h`, điền SSID/mật khẩu Wi-Fi và endpoint/tài khoản MQTT của ESP. Endpoint là `mqtts://<hostname>:8883`. Node ID mặc định `edge_001`. Cần cho tài khoản MQTT của ESP publish `weathernet/v3/nodes/edge_001/telemetry` và `.../config/reported`, subscribe `.../config/desired` và `.../ota/request`. `WEATHER_SENSOR_1_GPIO` và `WEATHER_SENSOR_2_GPIO` hiện để `-1` làm chỗ điền chân; chưa có driver cảm biến hay số đo thực cho đến khi chốt loại cảm biến và sơ đồ dây.

Board cần flash **4 MiB**. Bảng phân vùng mới có `ota_0`, `ota_1` và `otadata`, thay vùng `weather_ring` cũ. Để chuyển từ firmware cũ sang bản này, phải nạp bootloader, partition table, otadata và app qua USB một lần:

```powershell
Set-Location weather
idf.py build
idf.py -p COMx flash monitor
```

Kiểm tra kích thước ảnh nhỏ hơn mỗi OTA slot (`0x1e0000`). Không dùng `erase-flash` khi chưa sao lưu cấu hình riêng. Board đang chạy firmware cũ không thể tự thực hiện lần chuyển bảng phân vùng này qua OTA.

## Bản tin chẩn đoán

ESP chỉ phát một schema `weathernet.esp.v1` lên topic `weathernet/v3/nodes/edge_001/telemetry` với QoS 2. Ví dụ:

```json
{"version":1,"source":"esp32c3","schema":"weathernet.esp.v1","node_id":"edge_001","id":"0123456789abcdef-00000001","sampled_at":1796500000000,"uptime_ms":12345,"lost_count":0,"config_version":0,"data":{"wifi_rssi":-61,"free_heap":120000}}
```

`sampled_at` là UTC milliseconds sau đồng bộ NTP; `id` là định danh bản tin theo lần khởi động. Backend giữ nguyên payload trong cột `measurements.payload` và API `/api/readings` để debug. Có thể lọc bản tin ESP bằng SQL `WHERE payload->>'schema' = 'weathernet.esp.v1'`. Không suy diễn `wifi_rssi` hay `free_heap` thành số đo cảm biến. Khi chốt GPIO/cảm biến, mở rộng `data` trong cùng schema.

## Cấu hình từ xa và OTA

Backend gửi cấu hình retained trên `.../config/desired`; ESP phản hồi trên `.../config/reported`. Web hỗ trợ chu kỳ bản tin, NTP và Wi-Fi. Mật khẩu Wi-Fi không trả về trình duyệt. Nếu Wi-Fi mới không đưa ESP trở lại MQTT trong 120 giây, ESP phục hồi Wi-Fi cũ và báo `rolled_back`. Node ID, chân phần cứng và MQTT của ESP không đổi từ web.

Tài khoản cấu hình gửi ảnh `.bin` qua web HTTPS. Backend cấp URL/token tải một giờ và mã SHA-256; ESP tải qua TLS, kiểm tra SHA-256 và dùng phân vùng OTA còn trống. Bootloader rollback được bật; ảnh mới phải kết nối MQTT để được đánh dấu hợp lệ. OTA chỉ cho ESP32-C3. Cần thử trên board thật cả trường hợp cập nhật thành công, mất mạng, ảnh lỗi và rollback trước khi dựa vào OTA từ xa.

## Chẩn đoán khi chưa lên MQTT

Log mong đợi: `Wi-Fi has IP`, `NTP time synchronized`, `EMQX connected`, `Queued ESP diagnostic`, `Broker confirmed QoS 2`. `WAIT_NTP` là chưa có giờ; `WAIT_MQTT_TLS` cần đọc dòng `MQTT error type=...`. ESP cần DNS, UDP 123 và TCP 8883 ra Internet.
