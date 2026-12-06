# WeatherNet — ESP32-C3, EMQX và React

ESP32-C3 gửi bản tin chẩn đoán trực tiếp lên EMQX Cloud qua MQTT/TLS. Backend lưu bản tin vào PostgreSQL; web React hiển thị dữ liệu qua Cloudflare Quick Tunnel. Arduino Nano đã được bỏ khỏi luồng hiện tại. Chân và loại cảm biến nối trực tiếp vào ESP chưa chốt, nên firmware **chưa tạo số đo cảm biến**.

Schema ESP duy nhất hiện tại là `weathernet.esp.v1`: `source=esp32c3`, `node_id`, `id`, `sampled_at`, `uptime_ms`, `config_version`, `lost_count` và `data` chứa `wifi_rssi`, `free_heap`. Khi bổ sung cảm biến, thêm số đo vào `data` trong cùng schema. Xem [hướng dẫn firmware](docs/FIRMWARE_SETUP.md).

## Cấu trúc dự án

| Thư mục | Nội dung |
|---|---|
| `weather/` | Firmware ESP-IDF cho ESP32-C3 |
| `web/` | Giao diện React và mã Worker/D1 cũ |
| `services/`, `scripts/`, `simulator/` | Backend, công cụ chạy cục bộ và mô phỏng |
| `infra/`, `docs/`, `tests/` | Cấu hình triển khai, hướng dẫn và kiểm thử |
| `build/`, `local-data/` | Tệp sinh ra khi chạy và dữ liệu cục bộ; Git bỏ qua |

## Chạy web trên Windows

Cần Python 3.11+, Node.js/npm và Internet. Tại thư mục repo:

```powershell
.\setup-local.ps1
.\build\local-runtime\Scripts\python.exe scripts\local_web.py use-emqx
.\start-web.ps1
.\build\local-runtime\Scripts\python.exe scripts\local_web.py status
```

Chỉ chạy `use-emqx` khi chưa có `local-data/mqtt.json`. Mở `public_url` từ lệnh status hoặc <http://127.0.0.1:8000>. Mật khẩu nằm trong `local-data/credentials.json`, không được commit:

| Tài khoản | Quyền |
|---|---|
| `dashboard_user` | Xem và quản lý mọi trạm |
| `viewer_user` | Chỉ xem |
| `config_user` | Chỉ cấu hình trạm `edge_001`; không xem lịch sử số đo |

Xem [hướng dẫn web](docs/LOCAL_WEB.md) và [EMQX](docs/EMQX_SETUP.md). Quick Tunnel tạo URL mới khi khởi động lại. Backend và PostgreSQL chỉ nghe trên loopback.

## Firmware và OTA

Điền Wi-Fi/MQTT trong `weather/main/device_config.h` (sao chép từ file mẫu, không commit). ESP dùng flash 4 MiB. Sau thay đổi bảng phân vùng, **phải nạp bản OTA đầu tiên qua USB một lần**. Chạy lệnh từ thư mục firmware:

```powershell
Set-Location weather
idf.py build
idf.py -p COMx flash monitor
```

Các bản tiếp theo có thể tải lên từ tài khoản cấu hình qua HTTPS. Firmware kiểm tra TLS, mã băm và ảnh trước khi chuyển phân vùng; bản mới phải kết nối MQTT để được xác nhận, nếu không sẽ rollback. Nạp qua USB vẫn là đường khôi phục. Wi-Fi đổi từ web được thử trong 120 giây rồi quay về cấu hình cũ nếu không lên MQTT. Host/tài khoản MQTT và Node ID của ESP giữ cố định.

Firmware/bảng phân vùng chưa được nạp và OTA chưa được kiểm tra trên board thật trong lần sửa này. Xem [các bước kiểm tra phần cứng](docs/FIRMWARE_SETUP.md).
