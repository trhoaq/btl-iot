# Ghi chú kiến trúc cũ — không dùng để setup hiện tại

File này giữ tên cũ để các liên kết không bị hỏng. Các hướng dẫn trước đây về VPS, Docker, Mosquitto, hai ring buffer và ESP deep sleep đã được thay thế bởi cấu hình đơn giản đang dùng.

## Cấu hình hiện tại

| Mục | Đang dùng |
|---|---|
| Thiết bị | ESP32-C3 SuperMini, ESP-IDF, `weather/main/gateway.cpp`, chạy liên tục; hiện gửi chẩn đoán, chờ chốt cảm biến/GPIO |
| MQTT | EMQX Cloud qua TLS 8883 |
| Backend | Telemetry, Device, Web chạy trực tiếp trên Windows |
| Database | PostgreSQL portable trên máy Windows |
| Public web | Cloudflare Quick Tunnel, polling 10 giây |
| Lưu khi mất điện ở thiết bị | Không có trong firmware hiện tại |
| Cấu hình từ xa | React và firmware ESP hỗ trợ chu kỳ bản tin, NTP, Wi-Fi và OTA; cần flash USB lần đầu |

Đọc [README](../README.md), [setup Windows](LOCAL_WEB.md), [EMQX](EMQX_SETUP.md) và [firmware](FIRMWARE_SETUP.md) để triển khai.

## Những file còn lại từ hướng cũ

| Tệp/thư mục | Ý nghĩa |
|---|---|
| `nano/`, `firmware/edge` | Mã thử nghiệm phần cứng cũ; không nằm trong firmware ESP-IDF hiện tại |
| `infra/*.service`, `infra/mosquitto.conf`, `infra/acl` | Mẫu triển khai Linux/Mosquitto; không được `start-web.ps1` dùng |
| `infra/cloudflared.yml.example` | Mẫu named tunnel có domain; launcher hiện tại dùng Quick Tunnel |
| `web/src/worker.js`, `web/wrangler.jsonc`, `web/migrations` | Backend Worker/D1 cũ; không phải API Python hiện tại |
| `simulator/send_station.py` | Gửi schema/Base64 cho topic cũ; không dùng để thử backend hiện tại |
| `simulator/vps_station.py` | Mẫu kết nối WSS cũ; dùng lệnh `local_web.py demo` cho quy trình hiện tại |
| `weather/main/weather.c`, `weather/main/telemetry.c` | Firmware UART trước đây; không nằm trong target hiện tại của CMake |
| `Ring` trong header giao thức, `tests/ring_test.cpp`, phân vùng `weather_ring` | Mã/kiểm thử/phân vùng còn giữ từ thiết kế cũ; không chứng minh firmware hiện tại lưu mẫu vào flash |

Không dùng lệnh Docker/PlatformIO/Wrangler từ tài liệu cũ để triển khai bản hiện tại. Frontend React được build vào `web/dist` và gọi API Python, nên deploy riêng frontend cùng Worker cũ không tạo thành một hệ thống tương thích.

VPS, domain cố định, SSE công khai, deep sleep, lưu bù qua mất điện, STM32 và AI cần một đợt triển khai/kiểm thử riêng nếu bổ sung lại. OTA đã có trong code nhưng chưa được thử trên board thật. Dung lượng pin khai báo trước đây cũng chưa phải kết quả đo thời lượng hoạt động.
