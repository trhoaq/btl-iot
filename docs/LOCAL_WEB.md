# Chạy web và backend trên Windows

Đây là quy trình hiện tại: ba service Python, PostgreSQL portable, EMQX Cloud và Cloudflare Quick Tunnel. Không cần Docker, VPS hay tên miền riêng để chạy thử. Giao diện dùng ECharts và polling 10 giây; endpoint SSE còn trong code nhưng không được launcher hiện tại chọn.

## Cài lần đầu

Dùng Windows x64, Python 3.11 trở lên (runtime đã kiểm tra trên Python 3.13), Node.js/npm và Internet. Chạy PowerShell bằng quyền người dùng thường vì PostgreSQL portable từ chối chạy dưới tài khoản quản trị đã nâng quyền. `setup-local.ps1` cài dependency rồi build giao diện React. Mọi lệnh dưới đây chạy ở thư mục gốc, ví dụ:

```powershell
cd D:\Code\BTLIoT\weather
.\setup-local.ps1
```

Script tạo Python venv và tải PostgreSQL/cloudflared vào `build`. Cấu hình Wi-Fi và MQTT của ESP ở `weather/main/device_config.h`; nếu chưa có thì sao chép `weather/main/device_config.example.h` rồi điền cục bộ. Nhập cấu hình cho backend:

```powershell
.\build\local-runtime\Scripts\python.exe scripts\local_web.py use-emqx
```

Lệnh tạo `local-data/mqtt.json` một lần. Nếu file đã tồn tại, sửa trực tiếp file đó khi cần; thay đổi `device_config.h` sau này **không tự cập nhật** cấu hình MQTT của backend. Chi tiết: [EMQX_SETUP.md](EMQX_SETUP.md).

## Bật, mở web và tắt

```powershell
.\start-web.ps1
.\build\local-runtime\Scripts\python.exe scripts\local_web.py status
```

Lần đầu sẽ khởi tạo DB và tài khoản cục bộ. Chờ có `public_url`, mở URL đó bằng máy tính hoặc điện thoại. URL không được cố định trong tài liệu vì đổi khi tạo lại tunnel. Web nội bộ: <http://127.0.0.1:8000>.

| Trạng thái launcher | Ý nghĩa |
|---|---|
| `starting` | Đang khởi động DB/service |
| `running` | Service web đã sẵn sàng; kiểm tra thêm `public_url` và thử truy cập |
| `local_only` | Web nội bộ còn chạy, tunnel chưa hoạt động; tự thử lại sau 60 giây rồi tăng dần tối đa 10 phút |
| `error` | Xem `error` trong trạng thái và log tương ứng |
| `stopped` | Đã dừng |

Kiểm tra cả `process_running`; file trạng thái cũ không chứng minh tiến trình còn sống. `running` cũng không chứng minh MQTT đã kết nối — kiểm tra health riêng ở hướng dẫn EMQX.

Trang mở đầu là form đăng nhập React. Ba tài khoản nằm trong `local-data/credentials.json` (file cục bộ, không commit): `dashboard_user` có quyền quản lý; `viewer_user` chỉ xem; `config_user` chỉ cấu hình `config_node=edge_001`, không tải lịch sử số đo. Nếu file credentials cũ thiếu tài khoản mới, lần khởi động sau tự tạo mật khẩu ngẫu nhiên mà không đổi mật khẩu cũ. Phiên hết hạn sau 12 giờ hoặc khi đăng xuất; khởi động lại web cũng kết thúc phiên. Không chép mật khẩu thật vào tài liệu/Git.

```powershell
.\stop-web.ps1
.\build\local-runtime\Scripts\python.exe scripts\local_web.py status
```

Chờ dừng xong trước khi bật lại. Máy chủ phải luôn bật, có Internet và không Sleep. Quick Tunnel là link thử nghiệm, không bảo đảm uptime. Không bấm bật lại liên tục khi Cloudflare trả 429.

## Service và phạm vi public

| Thành phần | Địa chỉ | Truy cập từ Internet |
|---|---|---|
| Web + API web | `127.0.0.1:8000` | Qua HTTPS Quick Tunnel, có đăng nhập |
| Telemetry | `127.0.0.1:8001` | Không trực tiếp |
| Device | `127.0.0.1:8002` | Không trực tiếp |
| PostgreSQL | `127.0.0.1:54329` | Không |
| EMQX Cloud | Host trong `mqtt.json`, TLS mặc định `8883` | Có, cần tài khoản/quyền MQTT |

Nếu không có `local-data/mqtt.json`, launcher dùng aMQTT tại `127.0.0.1:1883` để thử nội bộ. Cấu hình đó không nhận ESP từ mạng ngoài. Khi dùng EMQX, launcher không mở broker cổng 1883 trên máy. Mosquitto không phải broker của quy trình này.

## Đăng ký và hiển thị trạm

Firmware ESP mặc định dùng `edge_001`. Telemetry lưu bản tin theo `node_id`; Device quản lý tên, tọa độ và ghi chú trong bảng `nodes`. Gửi dữ liệu MQTT **không tự đăng ký trạm**. Bản ESP hiện chỉ gửi chẩn đoán Wi-Fi/RAM, chưa có cảm biến.

Service Device tự tạo metadata tối thiểu cho `config_node` (mặc định `edge_001`) trên DB mới. Tọa độ vẫn để trống cho đến khi nhập vị trí thực; nếu trạm đã tồn tại thì giữ nguyên metadata.

Backend mới không tự tạo trạm Nano/STM32. DB cũ vẫn giữ các hàng và payload lịch sử của `nano_001`, `stm32_001` để tra cứu, nhưng đánh dấu `archived` và ẩn chúng khỏi danh sách trạm hiện tại. Tài khoản cấu hình chỉ được phép thao tác `edge_001`.

Tài khoản quản lý có form sửa tên, tọa độ và ghi chú trạm. API `PUT /api/stations/edge_001/metadata` nhận JSON gồm `name`, `latitude`, `longitude`, `note`; dùng tọa độ thực tế. API này chỉ sửa trạm đã có, trả 404 nếu chưa đăng ký. Khi chưa có tọa độ, trạm vẫn ở danh sách nhưng không có marker trên bản đồ. Tài khoản chỉ xem không được gọi API sửa metadata hoặc cấu hình.

<a id="lich-su-va-trang-thai"></a>
## Lịch sử và trạng thái

API `/api/readings?node_id=...` lọc `sampled_at` trong 24 giờ gần nhất; trường trả về tên `receivedAt` cũng lấy từ `sampled_at`, không phải thời gian DB chèn bản ghi. Mỗi dòng có `payload` nguyên bản, gồm `schema=weathernet.esp.v1` khi nguồn là ESP32-C3, để tiện debug. Firmware dùng giờ UTC lúc ESP tạo bản tin. Giao diện hiển thị theo múi giờ trình duyệt.

**Giới hạn chưa giải quyết:** API dùng `ORDER BY sampled_at,id LIMIT 5000` và biểu đồ giữ tối đa 5.000 điểm/chỉ số. Với chu kỳ ESP 5 giây, 24 giờ có khoảng 17.280 bản ghi; truy vấn có thể thiếu dữ liệu mới sau khi vượt giới hạn. Cần phân trang/truy vấn lại để hiển thị đầy đủ lịch sử.

PostgreSQL hiện **không tự xóa** số đo sau 24 giờ. Khoảng lọc trên web khác với thời gian lưu DB; dung lượng sẽ tăng theo thời gian. Dữ liệu nằm ở `local-data/pgdata` và còn sau khi dừng/bật lại server.

| Trạng thái trạm | Tuổi timestamp mới nhất |
|---|---|
| Chờ số đo | Chưa có timestamp hợp lệ |
| Online | Không quá 90 giây |
| Stale | Trên 90 đến 300 giây |
| Offline | Trên 300 giây |

Trạng thái này dựa trên số đo, không phải MQTT Last Will. Web có bản đồ, danh sách và thông số ở bên dưới để tự cuộn; không tab và không UART raw.

## Cấu hình từ xa và OTA

Tài khoản quản lý và tài khoản cấu hình được sửa chu kỳ bản tin ESP (1–300 giây), máy chủ NTP, Wi-Fi và metadata, cũng như gửi firmware ESP32-C3 qua HTTPS. `PUT /api/stations/{node}/config` trả `pending`; chỉ trạng thái `reported.status=applied` cùng phiên bản mới xác nhận ESP đã áp dụng. Wi-Fi mới được thử 120 giây rồi quay về mạng cũ nếu không kết nối MQTT. Firmware ESP cũ chưa nhận lệnh này; phải nạp bản mới và bảng phân vùng OTA qua USB một lần. MQTT/Node ID của ESP không đổi qua web.

## Dữ liệu mô phỏng

```powershell
.\build\local-runtime\Scripts\python.exe scripts\local_web.py demo --seconds 300
```

Script tạo `demo_hanoi_001` với tên/ghi chú **mô phỏng**, tọa độ minh họa Hoàn Kiếm; gửi 30 mẫu lịch sử trong 15 phút rồi gửi mỗi 30 giây khoảng 5 phút qua broker đang cấu hình. Đây là chu kỳ riêng của simulator. Dừng simulator thì trạm chuyển Stale/Offline theo bảng trên; web vẫn chạy.

Không dùng `simulator/send_station.py` cho backend hiện tại: script đó thuộc luồng Worker/D1 cũ.

## Tệp cục bộ và xử lý lỗi

| Tệp/thư mục | Vai trò |
|---|---|
| `local-data/credentials.json` | Đăng nhập web, mật khẩu PostgreSQL và tài khoản broker nội bộ dự phòng |
| `local-data/mqtt.json` | Địa chỉ/tài khoản EMQX cho backend và simulator |
| `local-data/runtime.json` | PID, trạng thái, link tunnel; không dùng làm cấu hình |
| `local-data/pgdata` | Dữ liệu PostgreSQL |
| `local-data/*.log` | Log supervisor, postgres, telemetry, device, web, tunnel; broker khi dùng aMQTT |
| `build/local-runtime` và `build/tools` | Runtime Python, PostgreSQL portable, cloudflared |

Không xóa `build` khi hệ thống đang dùng runtime ở đó. Không xóa `local-data` nếu muốn giữ DB và cấu hình. Chưa có job backup tự động; cần sao lưu DB trước khi di chuyển máy hoặc bảo trì. Đổi mật khẩu web bằng trường `dashboard_password`, `viewer_password` hoặc `config_password` rồi khởi động lại; không tự sửa `database_password` của DB đã khởi tạo. Sau khi sửa React frontend, chạy `npm run build` trong `web` rồi khởi động lại web.

Nếu cổng đã có ứng dụng khác dùng, launcher báo lỗi thay vì tắt ứng dụng đó. Với `MQTT offline` trên ESP, dùng phần [chẩn đoán firmware](FIRMWARE_SETUP.md#chẩn-đoán-khi-chưa-lên-mqtt). Web hiện phục vụ bản React build ở `web/dist`; không deploy `web/public` bằng Wrangler lên Worker/D1 cũ.

Tham khảo dịch vụ tunnel: [Cloudflare Quick Tunnels](https://developers.cloudflare.com/tunnel/get-started/quick-tunnels/).
