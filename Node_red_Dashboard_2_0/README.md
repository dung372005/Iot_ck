# Node-RED Dashboard 2.0

## Khởi chạy Node-RED từ project

1. Dùng Node.js **22.9 trở lên**. Từ thư mục gốc, chạy:

   ```powershell
   Set-Location Node_red_Dashboard_2_0
   Copy-Item .env.example .env
   npm ci
   ```

2. Sửa `.env`, điền `PET_HOTEL_MQTT_HOST` giống firmware. Có thể đặt `NODE_RED_CREDENTIAL_SECRET` bằng một chuỗi ngẫu nhiên riêng trước khi lưu tài khoản MQTT. Nếu để trống, Node-RED tự sinh khóa cục bộ. Nếu cổng 1880 đang được instance cũ sử dụng, đặt `PORT=1881`.
3. Chạy `npm start` **ngay trong thư mục `Node_red_Dashboard_2_0`**. Flow được nạp từ `flows.json`; CA TLS đọc theo đường dẫn tương đối `../SourceCode/certs/broker-ca.pem`.
4. Mở editor tại `http://127.0.0.1:1880`. Mở node MQTT, bấm bút chì cạnh broker **Pet Hotel · MQTT TLS**, vào **Security** và điền tài khoản MQTT dành cho Node-RED. Bấm **Update → Done → Deploy**. Giữ xác minh CA và hostname bật. Nếu bạn chọn cổng 1881, đổi cổng trên tất cả URL.
5. Mở `http://127.0.0.1:1880/pet-hotel/home`. Khi ESP32 online, kiểm tra dữ liệu ở **Hệ thống giám sát**, sau đó thử từng kênh **LED**, **Quạt** và **FOOD**.

| Topic | Hướng |
|---|---|
| `hotel/status`, `hotel/env`, `hotel/cage/{1,2}/status` | ESP32 gửi, Node-RED nhận |
| `hotel/cage/{1,2}/cmd` | Node-RED gửi, ESP32 nhận. Ví dụ `{"fan":1}`, `{"light":0}`, `{"feed":1}` |

