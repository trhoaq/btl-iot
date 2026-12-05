# WeatherNet — Nano, ESP32-C3 và EMQX

Phiên bản hiện tại dùng Arduino Nano đọc cảm biến, gửi UART mỗi **5 giây** sang ESP32-C3 SuperMini. ESP chạy **ESP-IDF**, đồng bộ giờ NTP rồi gửi MQTT/TLS lên EMQX Cloud. Backend và PostgreSQL chạy trực tiếp trên Windows; Cloudflare Quick Tunnel đưa web ra Internet.

```text
Cảm biến → Nano (.ino) → UART 9600, 8N1 → ESP32-C3 (ESP-IDF)
                                             ↓ MQTT/TLS :8883
                                         EMQX Cloud
                                             ↓ subscribe
                                Telemetry → PostgreSQL
                                                   ↑
Trình duyệt ← HTTPS Quick Tunnel ← Web service ← Device / Telemetry
```

## Bắt đầu

Chạy PowerShell tại thư mục gốc dự án. Trên máy mới, cài runtime một lần và nhập cấu hình EMQX sau khi điền `main/device_config.h`:

```powershell
.\setup-local.ps1
.\build\local-runtime\Scripts\python.exe scripts\local_web.py use-emqx
```

Nếu `local-data/mqtt.json` đã có thì bỏ qua lệnh `use-emqx`; lệnh không ghi đè file cũ. Sau đó:

```powershell
.\start-web.ps1
.\build\local-runtime\Scripts\python.exe scripts\local_web.py status
```

Mở `public_url` trong kết quả, hoặc <http://127.0.0.1:8000> trên máy chủ. Username mặc định `weather`; mật khẩu là `dashboard_password` trong `local-data/credentials.json`. Tài liệu không chứa mật khẩu thật. Dừng bằng `./stop-web.ps1`.

## Tài liệu sử dụng

| Tài liệu | Nội dung |
|---|---|
| [Firmware và đấu dây](docs/FIRMWARE_SETUP.md) | ESP-IDF, Arduino IDE, cảm biến, UART, NTP và log chẩn đoán |
| [Chạy web trên Windows](docs/LOCAL_WEB.md) | Cài đặt, bật/tắt, đăng nhập, trạm, mô phỏng, phạm vi public và giới hạn lịch sử |
| [Kết nối EMQX](docs/EMQX_SETUP.md) | Cấu hình cục bộ, TLS, topic, JSON và kiểm tra backend |
| [Ghi chú kiến trúc cũ](docs/VPS_SETUP.md) | Phân biệt các file cũ với cấu hình đang dùng |

## Những thông số phải khớp

| Mục | Giá trị hiện tại |
|---|---|
| Trạm thật mặc định | `edge_001` ở cả Nano và ESP |
| Chu kỳ Nano | `PERIOD_MS = 5000` trong `nano/nano.ino` |
| UART | Nano D3 TX → ESP GPIO8 RX; ESP GPIO7 TX → Nano D2 RX; 9600, 8N1 |
| MQTT dữ liệu | `weathernet/v3/nodes/edge_001/telemetry`, QoS 2 |
| Thời gian bản tin | `sampled_at` là UTC milliseconds tại lúc ESP xử lý mẫu sau khi có NTP |
| Cập nhật web | Polling mỗi 10 giây khi trang đang hiển thị |
| Hiển thị | Bản đồ Hà Nội, danh sách trạm, thông số và ECharts ở phía dưới; không tab, không UART raw |

Nano dùng sketch `.ino`, ESP dùng ESP-IDF; không dùng PlatformIO trong quy trình hiện tại. Người dùng tự Verify/Upload hoặc flash board. Chuyển mức tín hiệu Nano 5 V xuống 3,3 V trước khi vào ESP; xem bảng đấu dây trong hướng dẫn firmware.

## Phạm vi và giới hạn

- Firmware đơn giản chạy liên tục: **không deep sleep, không ring buffer dữ liệu, không lưu qua mất điện, không ACK/CRC UART, không áp dụng cấu hình từ web**. Các mẫu mới khi chưa có mạng/giờ bị bỏ. Hàng đợi MQTT trong RAM không phải bộ nhớ bền vững.
- Backend Device vẫn có API cấu hình và web vẫn có form lưu chu kỳ. Lưu thành công chỉ tạo yêu cầu `pending`; ESP hiện tại không nhận lệnh đó. Đổi chu kỳ thực tế bằng `PERIOD_MS` trong sketch rồi nạp lại Nano.
- API lọc theo 24 giờ gần nhất nhưng còn giới hạn **5.000 bản ghi**, sắp xếp cũ → mới. Chu kỳ 5 giây tạo 17.280 bản ghi/ngày, nên **chưa trả đủ cả 24 giờ và có thể thiếu số đo mới ở phần biểu đồ** khi vượt giới hạn. Đây là giới hạn code hiện tại, không phải chính sách xóa DB; xem [chi tiết](docs/LOCAL_WEB.md#lich-su-va-trang-thai).
- Chỉ web và MQTT EMQX truy cập được từ Internet. PostgreSQL và API service riêng chỉ nghe trên loopback. Máy Windows phải bật, có mạng và không Sleep; link Quick Tunnel thay đổi khi tạo lại.
- OTA, AI, tự khởi động theo Windows và sao lưu DB tự động chưa triển khai. MQTT QoS 2 không phải xác nhận database đã lưu.

Firmware ESP đã build được và có kiểm thử parser UART trên máy. Log phần cứng do người dùng cung cấp xác nhận ESP đã đọc được mẫu Nano; log `MQTT offline` trước đó chưa đủ để xác nhận đường truyền ESP → web. Kiểm tra `Network status=ONLINE`, `Broker confirmed QoS 2` và timestamp trên web sau khi nạp bản chẩn đoán.
