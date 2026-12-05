# Chạy web ra Internet miễn phí trên Windows

Máy này chạy PostgreSQL và ba service Python, không cần Docker hay VPS. MQTT kết nối EMQX Cloud khi có `local-data/mqtt.json`; nếu chưa cấu hình thì dùng aMQTT nội bộ. Cloudflare Quick Tunnel cấp link HTTPS tạm. Web dùng polling mỗi 10 giây vì Quick Tunnel không hỗ trợ SSE. HTML/CSS được giữ nguyên.

## Bật / tắt

Mở PowerShell tại `D:\Code\BTLIoT\weather`:

```powershell
.\start-web.ps1
.\build\local-runtime\Scripts\python.exe scripts\local_web.py status
```

Chờ trạng thái `running` và trường `public_url`. Mở URL đó từ máy tính hoặc điện thoại. Tài khoản nằm trong `local-data/credentials.json`: `dashboard_user` và `dashboard_password`. Không chia sẻ file này: nó còn chứa mật khẩu DB và MQTT.

Web nội bộ: <http://127.0.0.1:8000>. Cả web nội bộ và web công khai đều yêu cầu đăng nhập. Nếu Cloudflare chưa cấp link (ví dụ lỗi 429), trạng thái là `local_only`: web và DB vẫn chạy, tunnel tự thử lại sau 60 giây rồi tăng dần tối đa 10 phút. Không bấm bật lại liên tục.

```powershell
.\stop-web.ps1
```

Chờ dừng xong trước khi bật lại. Máy phải luôn bật, có Internet và không sleep. Khởi động lại tunnel sẽ cấp link mới. Đây là cách chạy thử; không có cam kết uptime hay địa chỉ cố định.

## Gửi dữ liệu mô phỏng

```powershell
.\build\local-runtime\Scripts\python.exe scripts\local_web.py demo --seconds 300
```

Script đăng ký trạm `demo_hanoi_001`, tọa độ Hoàn Kiếm và ghi chú **DỮ LIỆU MÔ PHỎNG**. Nó gửi lịch sử 15 phút rồi tiếp tục mỗi 30 giây trong 5 phút qua MQTT QoS 2 → Telemetry → PostgreSQL → web. Đây không phải dữ liệu ESP. Dừng mô phỏng thì trạm chuyển Stale sau 90 giây, Offline sau 300 giây. Nano và STM32 vẫn hiện riêng; chưa có số đo thì hiện Chờ số đo.

Web đọc dữ liệu trong 24 giờ gần nhất theo `sampled_at`. Dữ liệu DB nằm ở `local-data/pgdata`; không xóa thư mục này nếu muốn giữ lịch sử.

## Phạm vi kết nối

Tunnel chỉ công khai web cổng 8000. PostgreSQL cổng 54329, Telemetry cổng 8001 và Device cổng 8002 chỉ lắng nghe `127.0.0.1`. Khi dùng EMQX, backend kết nối ra broker qua TLS; không mở broker cổng 1883 trên máy.

Xem [kết nối EMQX](EMQX_SETUP.md) để biết topic và định dạng dữ liệu. ESP có thể kết nối cùng EMQX từ mạng khác, nhưng cần firmware và quyền MQTT phù hợp. Chưa xác minh thiết bị thật. Cấu hình từ xa trên web lưu được yêu cầu; giao diện chưa hiển thị đầy đủ trạng thái thiết bị đã áp dụng. OTA và AI chưa triển khai.

Không mở port router để dùng web này. Không deploy thư mục web hiện tại lên Worker/D1 cũ: giao diện mới dùng API của ba service Python.

## Khi lỗi

Xem `local-data/runtime.json` và các file `local-data/*.log`: `supervisor`, `postgres`, `broker`, `telemetry`, `device`, `web`, `tunnel`. Nếu cổng đã có tiến trình khác dùng, script sẽ báo lỗi thay vì tắt tiến trình đó. Thư mục `local-data` đã được bỏ qua trong Git.

Runtime đã cài tại `build/local-runtime`, PostgreSQL portable tại `build/tools/pgsql`, cloudflared tại `build/tools/cloudflared.exe`. Không xóa `build` khi đang chạy. Cài lại ở máy khác bằng `setup-local.ps1`, sau đó chạy `start-web.ps1`.

Tham khảo: [Cloudflare Quick Tunnels](https://developers.cloudflare.com/tunnel/get-started/quick-tunnels/).
