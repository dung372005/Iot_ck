# Firmware ESP32

## Build và nạp firmware

1. Cài extension **PlatformIO IDE** trong VS Code. Mở **thư mục SourceCode**, nơi có `platformio.ini`.
2. Tạo cấu hình cục bộ từ file mẫu. Tại PowerShell trong `SourceCode` chạy:

   ```powershell
   Copy-Item include/secrets/Secrets.example.h include/secrets/Secrets.h
   ```

3. Điền `WIFI_SSID`, `WIFI_PASSWORD`, `MQTT_HOST`, `MQTT_USERNAME` và `MQTT_PASSWORD` trong `Secrets.h`. Host là hostname broker, ví dụ `broker.example.com`, cổng TLS **8883** đã có trong `Config.h`. Đối chiếu CA với deployment bạn dùng.
4. Cắm ESP32 và chạy trong **PlatformIO Terminal**:

   ```sh
   pio run
   pio run -t upload
   pio device monitor -b 115200
   ```

   Có thể dùng nút **Build**, **Upload** và **Monitor** của PlatformIO. Khi dùng COM cố định, truyền `--upload-port COM9` cho lệnh Upload nếu đó đúng là cổng board của bạn.
5. Chờ `[WiFi] IP ...` và `[MQTT] Online` trên Serial. PlatformIO tải DHTesp, PubSubClient và ArduinoJson theo `lib_deps`. PWM servo dùng LEDC trong ESP32 core.

Các chân GPIO và thông số vận hành nằm trong `include/Config.h`. [Bản vẽ mô hình Fomex](Layout/ban-ve-pet-hotel-fomex.pdf).
