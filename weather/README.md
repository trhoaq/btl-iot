# Dashboard UART cho ESP32-C3 SuperMini

ESP-IDF 5.3.5 đọc UART1 ở GPIO7 (TX), GPIO8 (RX), 9600 baud, 8N1. USB Serial/JTAG tiếp tục hiển thị dữ liệu UART và log kết nối. Luồng web là ESP32 → EMQX Cloud qua MQTT/TLS → Cloudflare Worker qua HTTPS → D1 → dashboard.

Dashboard nhận JSON có các chỉ số trong `data`, JSON phẳng và `khóa=giá trị`. Nhiệt độ mặc định là biểu đồ đường, độ ẩm là thanh mức, độ rọi là thẻ số, mật độ bụi là biểu đồ cột. Điện áp, dòng điện và công suất hiện `—` khi bản tin gửi `null`. Có thể đổi kiểu hiển thị từng ô. Dữ liệu UART thô nằm bên dưới.

## 1. Cloudflare Workers và D1

Trong thư mục `web`, dùng Node.js và một tài khoản Cloudflare ở gói Free:

```powershell
npx --yes wrangler@4.171.0 login
npx --yes wrangler@4.171.0 d1 create weather-uart
```

Điền `database_id` được trả về vào `web/wrangler.jsonc`. Nếu Wrangler tự cập nhật cấu hình, giữ binding `DB` và thư mục `migrations/`.

```powershell
npx --yes wrangler@4.171.0 d1 migrations apply weather-uart --remote
npx --yes wrangler@4.171.0 deploy
npx --yes wrangler@4.171.0 secret put DASHBOARD_PASSWORD
npx --yes wrangler@4.171.0 secret put INGEST_TOKEN
```

Nhập hai bí mật khác nhau tại lời nhắc của Wrangler. Dùng tên đăng nhập `weather` cùng `DASHBOARD_PASSWORD` ở URL HTTPS Wrangler in ra. Trước khi đặt mật khẩu, Worker từ chối truy cập dashboard. `INGEST_TOKEN` dùng riêng cho webhook. Không dùng mật khẩu Wi-Fi cho dashboard, MQTT hoặc webhook.

## 2. EMQX Cloud Serverless

1. Tạo deployment Serverless với **Monthly Spend Limit = 0**. Tạo tài khoản MQTT riêng cho ESP32. Trong phân quyền theo username, cho phép publish lên `weather/supermini/uart` và đặt quy tắc từ chối cho các thao tác còn lại. Dùng địa chỉ MQTT TLS và cổng trên trang Overview của deployment.
2. Tạo connector **HTTP Server** trỏ đến URL HTTPS của Worker. Tạo rule chọn `payload` từ topic của ESP32:

   ```sql
   SELECT payload FROM "weather/supermini/uart"
   ```

3. Thêm HTTP action `POST` tới `/api/ingest`. Đặt header `Content-Type: application/json` và `Authorization: Bearer <INGEST_TOKEN>`. Đặt body chính xác là `${payload}` để webhook gửi đối tượng JSON firmware đã publish. Phản hồi `204` là đã nhận, kể cả khi bản tin được gửi lặp.

## 3. Firmware và kiểm tra ngoài Wi-Fi

Mở `main/device_config.h`. Nếu chưa có file, sao chép `main/device_config.example.h` sang tên đó. Điền Wi-Fi, URI `mqtts://<host>:<port>`, username và mật khẩu tài khoản MQTT của ESP32. File cấu hình này nằm trong `.gitignore`.

```powershell
idf.py set-target esp32c3
idf.py build
idf.py -p COM12 build flash monitor
```

Chạy `set-target` khi thiết lập dự án lần đầu. Dùng số COM Windows báo nếu board đổi cổng. Kiểm tra log `Wi-Fi connected`, `MQTT connected`, sau đó mở dashboard bằng 4G/5G và đối chiếu một dòng UART với mục dữ liệu thô trên web.

ESP gửi tối đa một lô mỗi 10 giây, giữ các dòng gần nhất trong bộ đệm 720 byte. Khi mất mạng hoặc dữ liệu đến nhanh hơn giới hạn, các dòng cũ có thể bị bỏ để ưu tiên dữ liệu mới. D1 giữ bản tin trong 24 giờ và dọn theo giờ. Dashboard tải tối đa 120 lô gần nhất khi mở và cập nhật mỗi 10 giây khi đang hiển thị.

## Chạy thử web cục bộ

Trong `web`, tạo `.dev.vars` với `DASHBOARD_PASSWORD` và `INGEST_TOKEN` dành riêng cho máy thử. D1 cục bộ dùng được với `database_id` mẫu trong cấu hình.

```powershell
npx --yes wrangler@4.171.0 d1 migrations apply weather-uart --local
npx --yes wrangler@4.171.0 dev --ip 127.0.0.1 --port 8787
```

Mở `http://127.0.0.1:8787` và đăng nhập bằng `weather`. Để gửi bản tin thử, gọi `POST /api/ingest` với token Bearer và JSON `{ "id": "0000000000000001-00000001", "data": "…" }`. Điền `data` bằng base64 của các dòng UART và đổi `id` ở mỗi lô thử mới.
