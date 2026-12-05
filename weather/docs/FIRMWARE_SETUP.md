# Firmware hiện tại: Nano gửi UART, ESP32-C3 chuyển lên EMQX

Bản hiện tại theo lựa chọn rút gọn: Nano đo và gửi mỗi **5 giây**; ESP chạy liên tục. Không deep sleep, không ring buffer dữ liệu, không ACK UART, không lưu bù qua mất điện và không áp dụng cấu hình từ web. Trường CRC trong header được giữ ở 0 để giữ bố cục khung, parser hiện không kiểm tra CRC.

## File dùng để nạp

- ESP32-C3 SuperMini: project ESP-IDF tại thư mục gốc; entry point `main/gateway.cpp`.
- Arduino Nano ATmega328P: mở `nano/nano.ino` trong Arduino IDE. Giữ kèm thư mục `nano/src` chứa `weather_protocol.h`; không chỉ sao chép một file `.ino` riêng.
- `firmware/edge` là bản thử nghiệm cũ, không dùng để nạp Nano trong hướng dẫn này. Không cần PlatformIO.

Thiết lập broker/backend theo [EMQX_SETUP.md](EMQX_SETUP.md) và mở web theo [LOCAL_WEB.md](LOCAL_WEB.md). Hai file `main/device_config.h` và `local-data/mqtt.json` là cấu hình riêng cho ESP và backend; sửa một file không tự cập nhật file còn lại.

## Đấu dây

| Nano | ESP32-C3 | Ghi chú |
|---|---|---|
| D3 (SoftwareSerial TX) | GPIO8 (RX) | Qua chuyển mức 5 V → 3,3 V; không nối thẳng tín hiệu 5 V vào ESP |
| D2 (SoftwareSerial RX) | GPIO7 (TX) | Có thể nối cho UART hai chiều; bản hiện tại chỉ gửi Nano → ESP |
| GND | GND | Chung mass |

Không cần dây WAKE. UART 9600 baud, 8N1. GPIO8 là chân strapping của ESP32-C3; tránh giữ nó LOW khi ESP khởi động. Không cấp trực tiếp pack 4 pin AAA nối tiếp vào chân 3V3; dùng nguồn ổn áp phù hợp với từng board.

Cảm biến giữ theo sketch bạn cung cấp: DHT22 tại D4; BH1750 và INA219 dùng I²C A4/A5; cảm biến bụi dùng A1 và D5. Công thức bụi giữ nguyên hệ số/calibration trong sketch, cần hiệu chuẩn theo cảm biến thực tế. INA219 được đổi mA → A và mW → W cho đúng đơn vị trên web.

## ESP-IDF

Điền cấu hình Wi-Fi và EMQX trong `main/device_config.h` (file cục bộ, không commit mật khẩu). Dùng địa chỉ `mqtts://<EMQX-hostname>:8883`; hostname không kèm scheme cũng được firmware tự thêm `mqtts://`. Chứng chỉ và tên máy chủ được xác minh bằng CA bundle.

`WEATHER_NODE_ID` phải khớp `NODE_ID` trong Nano, mặc định `edge_001`. ESP không dùng ID của trạm mô phỏng.

Trong ESP-IDF terminal tại thư mục dự án:

```powershell
idf.py build
idf.py -p COMx flash monitor
```

Thay `COMx` bằng cổng ESP thực tế. Người dùng tự chạy lệnh nạp. Cấu hình hiện tại dành cho flash **4 MiB**; kiểm tra dung lượng board trước khi nạp. Bảng phân vùng còn giữ vùng `weather_ring` từ bản trước nhưng firmware đơn giản không đọc/ghi vùng này. Không cần `erase-flash` để cập nhật firmware thường lệ.

Console USB Serial/JTAG và UART cảm biến là hai cổng riêng. Log mong đợi: `Wi-Fi has IP`, `NTP time synchronized`, `EMQX connected`, `UART DATA`, `Queued ...`, rồi `Broker confirmed QoS 2 ...`.

## Arduino IDE

1. Cài **Arduino AVR Boards**, chọn **Arduino Nano / ATmega328P** và cổng đúng. Nếu board dùng bootloader cũ, chọn **ATmega328P (Old Bootloader)**.
2. Trong Library Manager cài **BH1750** (Christopher Laws), **DHT sensor library** (Adafruit), **Adafruit INA219** và các dependency mà IDE yêu cầu (Adafruit Unified Sensor / BusIO).
3. Mở `nano/nano.ino`, bấm **Verify**, rồi tự bấm **Upload**. Serial Monitor 9600 sẽ hiện `sent seq=...` mỗi 5 giây.

## Thời gian và dữ liệu

ESP lấy giờ UTC qua NTP sau khi Wi-Fi lên và chỉ bắt đầu MQTT khi NTP đã đồng bộ trong lần chạy đó. `sampled_at` của bản đơn giản là **thời gian ESP nhận và xử lý mẫu**, không phải timestamp do Nano tạo. `uptime_ms` vẫn mang thời gian chạy của Nano. Nano không có RTC trong bản này.

Nano gửi khung nhị phân little-endian gồm header 9 byte và `Record` 83 byte, không gửi JSON văn bản trên dây UART. Parser dùng magic/độ dài để tách khung và chưa kiểm tra CRC. `boot=0000000000000000` trong log UART là giá trị của sketch đơn giản; ID MQTT được ESP tạo riêng từ boot ID ngẫu nhiên và bộ đếm, nên trường này không chứng minh lỗi kết nối.

Khi MQTT chưa kết nối hoặc chưa có giờ, mẫu mới bị bỏ và có log. MQTT có hàng đợi thử lại trong RAM giới hạn 32 KiB; mất nguồn sẽ mất hàng đợi. `Queued` chỉ có nghĩa đã xếp vào RAM, còn `Broker confirmed` là xác nhận từ EMQX, không phải ACK của database.

Topic: `weathernet/v3/nodes/edge_001/telemetry`, QoS 2. JSON đúng schema backend hiện tại. Trạm phải có bản ghi trong bảng `nodes` để xuất hiện trong danh sách web; có số đo nhưng chưa có tọa độ thì chưa đặt được marker lên bản đồ.

Firmware không gửi schema tên/tọa độ/ghi chú; đăng ký và sửa metadata tại backend theo [hướng dẫn trạm](LOCAL_WEB.md#đăng-ký-và-hiển-thị-trạm). Trạm thật là `edge_001`; `demo_hanoi_001` chỉ dành cho simulator. Form cấu hình chu kỳ trên web không thay đổi `PERIOD_MS`; phải sửa sketch và nạp lại Nano.

Chu kỳ 5 giây hiện vượt khả năng trả đủ lịch sử 24 giờ của API giới hạn 5.000 bản ghi. Xem [giới hạn lịch sử](LOCAL_WEB.md#lich-su-va-trang-thai) để không nhầm việc MQTT vẫn gửi với việc biểu đồ đã hiển thị đầy đủ.

## Kiểm tra trên mạch

- Nạp cả hai firmware cùng phiên bản giao thức; xem log Nano và ESP.
- Kiểm tra giá trị thực tế, đơn vị INA219 và tên trạm trên web.
- Thử tắt/bật router: ESP phải kết nối lại; bản này chấp nhận mất các mẫu khi offline.
- Thử tắt/bật nguồn: ESP lấy lại NTP trước khi gửi; không có chức năng gửi bù dữ liệu cũ.

Build thành công chưa thay thế kiểm thử trên mạch, cảm biến và đường chuyển mức thực tế.

Đã kiểm tra build ESP-IDF và parser UART trên máy. Log người dùng cung cấp cho thấy ESP nhận được giá trị cảm biến từ Nano; chưa dùng log đó để kết luận MQTT của board đã Online. Trạm mô phỏng nhận được dữ liệu trên web là kiểm thử backend, không thay thế kiểm tra board thật. Firmware Nano cần Verify/Upload bằng Arduino IDE trong quy trình của người dùng.

## Chẩn đoán khi chưa lên MQTT

Firmware in `Network status=...` mỗi 10 giây:

| Trạng thái | Kiểm tra |
|---|---|
| `WAIT_WIFI` | SSID/mật khẩu, sóng 2,4 GHz; xem `Wi-Fi disconnected reason=...` |
| `WAIT_DHCP` | ESP đã kết nối AP nhưng router chưa cấp IP |
| `WAIT_NTP` | Kiểm tra DNS và UDP 123; TLS chưa khởi động vì chưa có giờ |
| `INVALID_MQTT_CONFIG` | Kiểm tra URI MQTT/TLS và các trường tài khoản cục bộ |
| `WAIT_MQTT_TLS` | Đọc `MQTT error type=... connack=... tls_esp=... cert_flags=... socket_errno=...` |
| `ONLINE` | Đã kết nối EMQX; sau `Queued` cần thấy `Broker confirmed QoS 2` |

Nếu chưa nhận được giờ sau 30 giây, firmware thử lần lượt server cấu hình và `time.google.com`; sau lần đồng bộ thành công giữ server đó. Timeout kết nối TLS là 10 giây. Không bỏ xác minh chứng chỉ và không dùng giờ giả để vượt qua TLS. Khi cần gửi log chẩn đoán, gửi từ lúc RESET; không gửi mật khẩu.
