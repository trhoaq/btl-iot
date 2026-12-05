# Chạy web và backend trên Windows

Đây là quy trình hiện tại: ba service Python, PostgreSQL portable, EMQX Cloud và Cloudflare Quick Tunnel. Không cần Docker, VPS hay tên miền riêng để chạy thử. Giao diện dùng ECharts và polling 10 giây; endpoint SSE còn trong code nhưng không được launcher hiện tại chọn.

## Cài lần đầu

Dùng Windows x64, Python 3.11 trở lên (runtime đã kiểm tra trên Python 3.13) và Internet. Mọi lệnh dưới đây chạy ở thư mục gốc, ví dụ:

```powershell
cd D:\Code\BTLIoT\weather
.\setup-local.ps1
```

Script tạo Python venv và tải PostgreSQL/cloudflared vào `build`. Cấu hình Wi-Fi và MQTT của ESP ở `main/device_config.h`; nếu chưa có thì sao chép `main/device_config.example.h` rồi điền cục bộ. Nhập cấu hình cho backend:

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

Đăng nhập bằng `dashboard_user` và `dashboard_password` trong `local-data/credentials.json`; username mặc định `weather`. Cả web nội bộ lẫn public đều dùng HTTP Basic Auth. Mật khẩu Wi-Fi, MQTT và dashboard là các cấu hình khác nhau. Không chép mật khẩu thật vào tài liệu/Git.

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

Firmware Nano/ESP mặc định dùng `edge_001`. Telemetry lưu số đo theo `node_id`; Device quản lý tên, tọa độ và ghi chú trong bảng `nodes`. Gửi dữ liệu MQTT **không tự đăng ký trạm**.

Trạm `edge_001` đã được thêm trên máy đang phát triển. Trên DB mới, sau khi bật service, có thể đăng ký bằng lệnh sau; lệnh giữ nguyên metadata nếu trạm đã tồn tại và không tự gán tọa độ giả:

```powershell
@'
import psycopg
from scripts.local_web import environment
with psycopg.connect(environment()['DATABASE_URL']) as db:
    db.execute(
        'INSERT INTO nodes(node_id,name,note) VALUES(%s,%s,%s) ON CONFLICT DO NOTHING',
        ('edge_001', 'Nano edge_001', '')
    )
'@ | .\build\local-runtime\Scripts\python.exe -
```

Backend còn tự tạo `nano_001` và `stm32_001` từ cấu hình cũ. Đó là các mục đăng ký, không chứng minh có hai trạm thật đang gửi. Không đổi ID firmware chỉ để khớp các mục cũ.

Web chưa có form thêm/sửa metadata. API có đăng nhập `PUT /api/stations/edge_001/metadata` nhận JSON gồm `name`, `latitude`, `longitude`, `note`; dùng tọa độ thực tế. API này chỉ sửa trạm đã có, trả 404 nếu chưa đăng ký. Khi chưa có tọa độ, trạm vẫn ở danh sách nhưng không có marker trên bản đồ.

<a id="lich-su-va-trang-thai"></a>
## Lịch sử và trạng thái

API `/api/readings?node_id=...` lọc `sampled_at` trong 24 giờ gần nhất; trường trả về tên `receivedAt` cũng lấy từ `sampled_at`, không phải thời gian DB chèn bản ghi. Firmware đơn giản dùng giờ UTC lúc ESP xử lý mẫu. Giao diện hiển thị theo múi giờ trình duyệt.

**Giới hạn chưa giải quyết:** API dùng `ORDER BY sampled_at,id LIMIT 5000` và biểu đồ giữ tối đa 5.000 điểm/chỉ số. Với Nano gửi mỗi 5 giây, 24 giờ có khoảng 17.280 bản ghi; 5.000 mẫu tương đương khoảng 6 giờ 57 phút. Vì truy vấn lấy phần cũ trước, khi vượt giới hạn, biểu đồ có thể không nhận phần dữ liệu mới dù danh sách trạm vẫn báo Online từ endpoint latest. Muốn đủ 24 giờ ở chu kỳ 5 giây cần sửa phân trang/truy vấn và cách nạp lịch sử; việc sửa tài liệu không thay đổi giới hạn code này.

PostgreSQL hiện **không tự xóa** số đo sau 24 giờ. Khoảng lọc trên web khác với thời gian lưu DB; dung lượng sẽ tăng theo thời gian. Dữ liệu nằm ở `local-data/pgdata` và còn sau khi dừng/bật lại server.

| Trạng thái trạm | Tuổi timestamp mới nhất |
|---|---|
| Chờ số đo | Chưa có timestamp hợp lệ |
| Online | Không quá 90 giây |
| Stale | Trên 90 đến 300 giây |
| Offline | Trên 300 giây |

Trạng thái này dựa trên số đo, không phải MQTT Last Will. Web có bản đồ, danh sách và thông số ở bên dưới để tự cuộn; không tab và không UART raw.

## Cấu hình từ xa còn trên giao diện

Form chu kỳ và `PUT /api/stations/{node}/config` vẫn còn trong web/backend, chấp nhận 30–300 giây và trả `pending`. **Firmware đơn giản không subscribe cấu hình và không gửi phản hồi applied**, nên thao tác lưu không đổi chu kỳ Nano 5 giây. Muốn đổi chu kỳ hiện tại, sửa `PERIOD_MS` trong `.ino` rồi nạp lại Nano. Metadata `period_ms` ở DB cũng không phải bằng chứng chu kỳ đang chạy trên board.

## Dữ liệu mô phỏng

```powershell
.\build\local-runtime\Scripts\python.exe scripts\local_web.py demo --seconds 300
```

Script tạo `demo_hanoi_001` với tên/ghi chú **mô phỏng**, tọa độ minh họa Hoàn Kiếm; gửi 30 mẫu lịch sử trong 15 phút rồi gửi mỗi 30 giây khoảng 5 phút qua broker đang cấu hình. Đây là chu kỳ riêng của simulator, không phải chu kỳ 5 giây của Nano. Dừng simulator thì trạm chuyển Stale/Offline theo bảng trên; web vẫn chạy.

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

Không xóa `build` khi hệ thống đang dùng runtime ở đó. Không xóa `local-data` nếu muốn giữ DB và cấu hình. Chưa có job backup tự động; cần sao lưu DB trước khi di chuyển máy hoặc bảo trì. Đổi mật khẩu web bằng trường `dashboard_password` rồi khởi động lại; không tự sửa `database_password` của DB đã khởi tạo.

Nếu cổng đã có ứng dụng khác dùng, launcher báo lỗi thay vì tắt ứng dụng đó. Với `MQTT offline` trên ESP, dùng phần [chẩn đoán firmware](FIRMWARE_SETUP.md#chẩn-đoán-khi-chưa-lên-mqtt). Không deploy `web/public` hiện tại bằng Wrangler lên Worker/D1 cũ.

Tham khảo dịch vụ tunnel: [Cloudflare Quick Tunnels](https://developers.cloudflare.com/tunnel/get-started/quick-tunnels/).
