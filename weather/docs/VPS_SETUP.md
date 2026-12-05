# WeatherNet hai tr?m v? hai l?p ring buffer

## Ki?n tr?c v? gi?i h?n

Tr?m Nano ATmega328P + ESP32-C3 v? tr?m STM32F103C8T6 + ESP32-C3 ho?t ??ng ??c l?p. MCU edge l?y m?u qua `sampleSensors`, t?ng h?p m?i 30 gi?y v? ghi ring 1. GPIO ??nh th?c ESP; ESP tr? READY, l?u ring 2 r?i UART ACK. ESP g?i MQTT QoS2, gi?i ph?ng sau MQTT_EVENT_PUBLISHED/PUBCOMP v? ng?. Kh?ng c? ACK database. Broker nh?n kh?ng ??ng ngh?a PostgreSQL ?? l?u; ??y l? gi?i h?n ???c ch?p nh?n.

M?i ring d?ng SPI NOR ngo?i 2 MiB, sector erase 4 KiB, page program 256 byte, m?c logic 3,3 V. Format ri?ng: slot 256 byte, record little-endian packed, 7 float32 theo th? t? temperature/humidity/illuminance/dust_density/voltage/current/power. M?i record gi? version, node, boot, sequence, sampled_ms, uptime, lost, bitmap valid v? CRC32 IEEE. Magic commit ghi cu?i; ACK ??i state m?t chi?u. Ch? erase sector kh?ng c?n record pending. UART stop-and-wait; retry gi? nguy?n bytes v? ??nh danh. ??m 8.192 slot v??t 2.880 record/24 gi?, c? h?n ch? reclaim theo sector.

Header UART packed: magic u16 0x4e57, type u8, length u16, payload CRC32 u32. DATA/ACK mang c?ng Record. READY/BUSY/SLEEP r?ng. CONFIG/CONFIG_RESULT mang version u32, period_ms u32, utc_ms i64. Gi?i h?n payload sizeof(Record); parser b? CRC sai, MCU retry m?i gi?y. Th?i gian ho?t ??ng m?ng m?c ti?u t?i ?a 15 gi?y, sau ?? gi? backlog v? ng?; th?i gian init/flash v? stop driver c?n ?o th?c t?.

Timestamp do MCU t?o l?c ??ng c?a s?. ESP ??ng b? UTC NTP v? MCU. Khi MCU ch?a bi?t gi?, timestamp=0 chuy?n th?nh null; server l?u nh?ng kh?ng ??a v?o c?a s? 24h hay latest. Kh?ng g?n gi? nh?n cho s? ?o c?. Lost counter b?o m?t do ??y buffer trong phi?n ch?y hi?n t?i; ch?a c? journal ri?ng cho b? ??m qua reset.

## ??u n?i m?u

| ESP32-C3 | K?t n?i |
|---|---|
| GPIO7 TX | RX MCU |
| GPIO8 RX | TX MCU |
| GPIO3 | Wake active-high t? MCU |
| GPIO0 | SPI NOR CLK |
| GPIO1 | SPI NOR MISO |
| GPIO4 | SPI NOR MOSI |
| GPIO5 | SPI NOR CS |
| GND | GND chung MCU, flash v? ngu?n |

Nano d?ng UART D0/D1, SPI D13/D12/D11, CS D10, WAKE D4. Ph?i chuy?n m?c t?n hi?u Nano 5 V xu?ng 3,3 V cho ESP/flash; t?ch USB serial Nano khi d?ng UART chung. STM32 d?ng USART1 PA9 TX/PA10 RX, SPI1 PA5/PA6/PA7, CS PA4, WAKE PB0. Flash c?n WP/HOLD k?o l?n ??ng m?c theo datasheet. GPIO8 ESP l? ch?n strap: ki?m tra t?n hi?u MCU khi reset tr??c khi ??u c? ??nh. Gi? wake th?p tr??c ESP ng?; n?u wake k?t cao ESP ch? d?ng timer d? ph?ng 30 gi?y ?? tr?nh v?ng l?p wake li?n t?c.

Pack m?i tr?m: 4 AAA 1,5 V n?i ti?p, dung l??ng ng??i d?ng cung c?p 259 mAh. Kh?ng n?i tr?c ti?p pack v?o ch?n 3V3. Ch?n b? ?n ?p ph? h?p d?i pin th?c t? v? d?ng ??nh Wi-Fi. Ch?a x?c ??nh h?a h?c pin, d?ng th?c t? v? th?i l??ng; ph?i ?o to?n tr?m g?m MCU, flash, ESP v? c?m bi?n. Firmware edge hi?n ch?a t?i ?u sleep MCU.

## Build v? n?p

ESP: sao ch?p `main/device_config.example.h` sang `main/device_config.h`; ??t WEATHER_NODE_ID kh?p nano_001 ho?c stm32_001, MQTT username c?ng t?n node v? password ri?ng. WEATHER_MQTT_URI l? `wss://mqtt.<domain>/mqtt`; ?i?n Wi-Fi c?c b?. `idf.py build`, sau ?? n?p khi ?? ki?m tra m?ch flash ngo?i. Entry point m?i l? main/gateway.cpp; firmware UART c? kh?ng c?n n?m trong target build.

Edge: c?i PlatformIO; `cd firmware/edge`, `pio run -e nano`, `pio run -e stm32`. N?p Nano qua USB bootloader, STM32 theo programmer th?c t?. `sampleSensors` hi?n l? adapter ch?a g?n driver: t?t c? metric invalid/null, kh?ng sinh s? ?o gi?. C?n t?ch h?p driver c?m bi?n v? calibration th?c t? t?i ??y tr??c nghi?m thu thu th?p. ??n v? backend/web: ?C, %, lx, ??n v? b?i c?n x?c ??nh, V, A, W.

## Ch?y VPS ho?c m?y Linux c? Docker

1. Sao ch?p infra/.env.example th?nh infra/.env, thay m?i m?t kh?u v? token. M?t kh?u PostgreSQL n?n d?ng chu?i hex ng?u nhi?n ?? kh?ng c?n escape URL.
2. T?o file m?t kh?u Mosquitto qua b?n l?nh b?n d??i. M?t kh?u telemetry/device ph?i kh?p infra/.env; hai m?t kh?u node ?i?n v?o ESP t??ng ?ng. L?nh ??u t?o m?i, c?c l?nh sau th?m user.

```sh
docker run --rm -it -v "$PWD/infra:/config" eclipse-mosquitto:2 mosquitto_passwd -c /config/passwords nano_001
docker run --rm -it -v "$PWD/infra:/config" eclipse-mosquitto:2 mosquitto_passwd /config/passwords stm32_001
docker run --rm -it -v "$PWD/infra:/config" eclipse-mosquitto:2 mosquitto_passwd /config/passwords telemetry
docker run --rm -it -v "$PWD/infra:/config" eclipse-mosquitto:2 mosquitto_passwd /config/passwords device
docker compose --env-file infra/.env up -d --build
```

3. T?o Named Tunnel tr?n Cloudflare, ??t token trong infra/.env. Public hostname app.<domain> chuy?n t?i http://web:8000; mqtt.<domain> chuy?n t?i http://mosquitto:9001. Cho ph?p WebSocket upgrade, kh?ng ??t trang ??ng nh?p Cloudflare Access tr??c endpoint MQTT. Kh?ng public c?ng PostgreSQL ho?c listener MQTT n?i b?.
4. Truy c?p app.<domain>, t?i kho?n weather v? DASHBOARD_PASSWORD. C? th? th? n?i b? t?i http://127.0.0.1:8080 qua SSH port forward. T?t c? t?i kho?n hi?n d?ng quy?n admin chung.
5. Nh?p v? tr? th?c t? b?ng PUT /api/stations/nano_001/metadata v?i JSON name,latitude,longitude,note v? Basic Auth. L?m t??ng t? stm32_001. Kh?ng t? g?n t?a ?? gi? cho thi?t b? th?t.

API gateway gi? GET /api/stations, GET /api/readings?node_id=..., th?m GET /api/stream (SSE), PUT /api/stations/{node}/config v?i period_ms 30000?300000 v? PUT metadata. Remote config gi? retained desired, version t?ng; MCU ?p d?ng t?i ranh gi?i t?ng h?p v? reported applied. N?u m?t k?t n?i, service ph?t l?i desired khi reconnect; UI c?n ch? reported trong metadata API ?? bi?t ?? ?p d?ng. SSE t? k?t n?i l?i v? l?y l?i c?a s? ??y ??, g?m backfill.

Telemetry v? Device s? h?u b?ng ri?ng trong c?ng PostgreSQL; phi?n b?n ??u d?ng chung credential database v? ch? truy c?p ch?o qua HTTP. Web kh?ng ghi DB. Online l? age timestamp <=90 gi?y, Stale <=300 gi?y, Offline >300 gi?y; ch?a c? timestamp h?p l? hi?n ch?. Ng? theo l?ch kh?ng t? l?m tr?m Offline. Sau thay ??i chu k? ??n 300 gi?y, gi? ng??ng tr?ng th?i c? ??nh theo y?u c?u m?c ??nh; c?n xem chu k? c?u h?nh khi di?n gi?i Stale.

C?a s? hi?n th? 24h theo sampled_at; database ch?a t? x?a l?ch s?. Thi?t l?p backup h?ng ng?y b?ng pg_dump v? ki?m tra restore tr??c v?n h?nh d?i h?n. OTA v? AI ch?a tri?n khai.

## T?ch kh?i b?n Cloudflare c?

Workers/D1 v? EMQX c? kh?ng t? chuy?n sang VPS. Kh?ng deploy web m?i b?ng Wrangler v? backend m?i d?ng SSE v? PostgreSQL. C?n d?ng VPS, ki?m tra hai node tr?n domain m?i r?i m?i chuy?n li?n k?t s? d?ng. Ch?a c? VPS/domain n?n ch?a c? tri?n khai production ho?c nghi?m thu end-to-end tr?n h? t?ng m?i.

## Ki?m th? b?t bu?c tr??c v?n h?nh

Ch?y tests/ring_test.cpp tr?n host; unittest validation/backend; build ?? ba target. Ki?m tra th?c t?: 24h m?t m?ng, power-cut khi commit v? ACK, UART CRC sai, ACK m?t, ring ??y, reconnect t?i c?c pha QoS2, wake stuck-high, sensor sampling kh?ng b? block qu? m?c b?i flash, config trong l?c ng? v? pin/d?ng ??nh. Host tests kh?ng thay th? fault injection v? ?o ngu?n tr?n board th?t.
