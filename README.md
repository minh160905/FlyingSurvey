# Flying Survey

Flying Survey là hệ thống mô phỏng điều khiển thiết bị bay khảo sát môi trường cho học phần IT4062, được viết hoàn toàn bằng **ngôn ngữ C** trên Ubuntu hoặc WSL chạy Ubuntu. Hệ thống gồm 3 chương trình độc lập (`bin/server`, `bin/client`, `bin/simulator`) trao đổi qua TCP socket theo giao thức đóng khung độ dài (length-prefixed framing), sử dụng `poll()` xử lý nhiều kết nối không chặn và SQLite để lưu trữ bền vững.

## Cài đặt và build

Chạy trên Ubuntu hoặc WSL chạy Ubuntu từ thư mục gốc của repo (không cần Python hay thư viện GUI ngoài):

```bash
sudo apt update
sudo apt install build-essential libsqlite3-dev libssl-dev
make
```

Lệnh `make` biên dịch công cụ `bin/embed_sql` (bằng C) để nhúng [db/schema.sql](db/schema.sql) vào server và tạo 3 chương trình chính:
- `bin/server`: máy chủ quản lý tài khoản, phiên, thiết bị, lịch bay, chuyển tiếp lệnh điều khiển và lưu báo cáo SQLite.
- `bin/client`: chương trình CLI tương tác cho người dùng điều khiển và theo dõi thiết bị.
- `bin/simulator`: chương trình mô phỏng thiết bị bay khảo sát môi trường.

## Client đồ họa GTK 3 (tùy chọn)

Trên Ubuntu Desktop hoặc WSL có WSLg, cài thêm GTK để dùng giao diện tiếng Việt. Lệnh `make` mặc định vẫn chạy độc lập với GTK.

```bash
sudo apt install libgtk-3-dev pkg-config
make all gui
./bin/client-gui --host 127.0.0.1 --port 9000
```

Chạy server ở terminal 1 như hướng dẫn bên dưới và dùng `bin/client-gui` ở terminal 2. CLI và GUI dùng chung nghiệp vụ C, mỗi tiến trình có kết nối và phiên đăng nhập riêng.

1. Kiểm tra kết nối bằng **PING**, đăng ký rồi nhập lại mật khẩu để đăng nhập.
2. Trong **Thiết bị**, nhập mã mới `SIM-01` và tên, bấm **Thêm**. Khởi động simulator ở terminal 3. Bấm **Làm mới danh sách** rồi chọn thiết bị. Các lệnh điều khiển, đổi tên và xóa áp dụng cho thiết bị trong danh sách đang chọn.
3. Bấm **Chi tiết** để tải thông số hiện tại. Bật thiết bị, đặt tốc độ và độ cao rồi bấm **Áp dụng thông số**.
4. Trong **Lịch bay**, tải các chặng và dùng số thứ tự từ 1 để thêm, sửa hoặc xóa chặng. Nhập tọa độ thập phân bằng dấu chấm.
5. Trong **Báo cáo**, xem dữ liệu mới nhất hoặc bật cập nhật mỗi 2 giây khi tab đang mở. Bấm **Tải lịch sử** và **Trang sau** để xem dữ liệu cũ hơn.
6. Vào **Tài khoản** để đổi mật khẩu. Khi mất phiên, kết nối lại bằng cách đăng nhập.

Kiểm thử GUI trên màn hình ảo với server dùng SQLite tạm chứa dữ liệu mẫu và simulator riêng:

```bash
sudo apt install xvfb xauth
make test-gui
# Tùy chọn lưu ảnh minh họa vào build/
GUI_SCREENSHOTS=build make test-gui
```

`make test` đo coverage của các chương trình mặc định. Dùng `make test-gui` để kiểm tra riêng GUI hoặc `make test-all` để đo cả GUI.


## Chạy nhanh với dữ liệu mẫu

Tạo cơ sở dữ liệu riêng từ thư mục gốc trên Ubuntu/WSL. Chỉ dùng tài khoản mẫu để demo trên máy cục bộ.

```bash
make all gui demo-data
./bin/server --host 127.0.0.1 --port 9000 --db demo.db
```

Ở terminal thứ hai, chạy `./bin/client-gui` hoặc `./bin/client`. Đăng nhập trực tiếp với một trong hai tài khoản sau.

| Tên đăng nhập | Mật khẩu demo | Thiết bị | Chặng | Báo cáo |
|---|---|---|---:|---:|
| demo_owner | SurveyDemo01 | SIM-01 | 4 | 105 |
| demo_owner | SurveyDemo01 | SIM-02 | 0 | 0 |
| demo_guest | SurveyDemo02 | SIM-03 | 4 | 12 |

Báo cáo mẫu được tạo bằng mô hình bay của simulator, cách nhau 2 giây. Trước khi chạy simulator, xem lịch sử của `SIM-01` để thử ba trang 50, 50 và 5 dòng. Chọn `SIM-02` để kiểm tra trường hợp chưa có dữ liệu. Các báo cáo cũ vẫn đọc được khi thiết bị offline.

Để điều khiển trực tiếp, chạy ở terminal thứ ba:

```bash
./bin/simulator --host 127.0.0.1 --port 9000 --device-id SIM-01
```

Làm mới danh sách, chọn `SIM-01`, bật nguồn và xem báo cáo tự động. Lần chạy sau có thể mở lại `demo.db` với cùng lệnh server. `make demo-data` từ chối ghi đè tệp có sẵn. Để tạo bộ dữ liệu mới, chạy `./bin/seed_demo demo-2.db` và chỉ định `--db demo-2.db` khi mở server. Các tệp DB được Git bỏ qua.

## Chạy ứng dụng

Ví dụ dưới đây dùng địa chỉ `127.0.0.1`, cổng `9000` và tệp dữ liệu `flying-survey.db`. Mở 3 terminal trong thư mục gốc của repo:

**Terminal 1 · Server**

```bash
./bin/server --host 127.0.0.1 --port 9000 --db flying-survey.db
```

Server tự khởi tạo schema khi mở tệp SQLite. Dùng lại cùng đường dẫn `--db` khi khởi động lại để giữ toàn bộ tài khoản, thiết bị, lịch bay và báo cáo. Dừng server bằng `Ctrl+C`.

**Terminal 2 · Client người dùng (CLI)**

```bash
./bin/client --host 127.0.0.1 --port 9000
```

Client cung cấp menu tương tác bằng tiếng Việt:
- Trước khi đăng nhập: Đăng nhập, Đăng ký tài khoản, Gửi PING kiểm tra kết nối.
- Sau khi đăng nhập:
  - Quản lý thiết bị: Danh sách, Thêm, Sửa tên, Xóa, Chi tiết.
  - Điều khiển từ xa: Bật/Tắt thiết bị, Thiết lập tốc độ (`0–30 m/s`) và độ cao (`0–500 m`).
  - Lịch bay & chặng bay: Xem lịch bay, Thêm chặng, Sửa chặng, Xóa chặng.
  - Báo cáo: Xem báo cáo mới nhất, Xem lịch sử báo cáo (phân trang).
  - Tài khoản: Đổi mật khẩu, Đăng xuất.

**Terminal 3 · Thiết bị bay mô phỏng (Simulator)**

```bash
./bin/simulator --host 127.0.0.1 --port 9000 --device-id SIM-01
```

`--device-id` cần khớp mã thiết bị đã tạo từ client. Simulator nhận tuyến bay từ server, thực thi lệnh bật/tắt, điều chỉnh tốc độ/độ cao và gửi báo cáo định kỳ (~2 giây/lần) gồm nhiệt độ, độ ẩm, AQI, tọa độ GPS, độ cao, tốc độ, trạng thái hoạt động, phần trăm pin và quãng đường còn có thể di chuyển.

## Kịch bản demo nộp bài

Dùng tệp SQLite mới cho mỗi lần demo. Tạo hai tài khoản mẫu `demo_owner` và `demo_guest`.

### 1. Tài khoản và quản lý thiết bị

1. Trên `./bin/client`, chọn **2. Đăng ký tài khoản** rồi **1. Đăng nhập** bằng `demo_owner` (có thể thử nhập sai mật khẩu trước để minh họa xác thực).
2. Chọn **2. Thêm** thiết bị mã `SIM-01`, tên `Thiet bi khao sat`. Dùng **1. Danh sách**, **5. Chi tiết**, **3. Sửa tên** để kiểm tra dữ liệu trả về từ server.
3. Tạo thêm thiết bị phụ `SIM-TMP`, chọn **4. Xóa** rồi kiểm tra lại danh sách.

### 2. Tạo và kiểm tra lịch bay

Chọn **9. Thêm chặng** cho `SIM-01` với các điểm tọa độ mẫu:

| Thứ tự | Vĩ độ (Lat) | Kinh độ (Lon) |
| ---: | ---: | ---: |
| 1 | 21.02875 | 105.85430 |
| 2 | 21.02900 | 105.85455 |
| 3 | 21.02880 | 105.85480 |

Chọn **8. Xem lịch** để kiểm tra thứ tự tăng dần. Thử **10. Sửa chặng** cho chặng 2, **11. Xóa chặng** cho chặng 3 rồi thêm lại chặng 3.

### 3. Điều khiển từ xa và theo dõi báo cáo

1. Khởi động `./bin/simulator --host 127.0.0.1 --port 9000 --device-id SIM-01` ở terminal 3. Trên client chọn **5. Chi tiết** để xác nhận thiết bị đã `ONLINE`.
2. Chọn **7. Đặt tốc độ & độ cao** (`12` m/s, `30` m), sau đó chọn **6. Bật/Tắt** và nhập `1` (Bật).
3. Chờ khoảng 8–10 giây, chọn **12. Mới nhất** và **13. Lịch sử** để quan sát GPS, độ cao, nhiệt độ, độ ẩm, AQI, trạng thái `FLYING`, pin và quãng đường còn lại.
4. Chọn **6. Bật/Tắt** và nhập `0` (Tắt), chờ kỳ báo cáo tiếp theo rồi kiểm tra trạng thái `OFF`.

### 4. Kiểm soát quyền truy cập và lưu trữ bền vững

1. Chọn **15. Đăng xuất**, đăng ký và đăng nhập bằng `demo_guest`. Thử xem chi tiết, bật thiết bị hoặc xem lịch sử của `SIM-01` — server trả lỗi thiếu quyền (`FORBIDDEN`).
2. Dừng server (`Ctrl+C`) và khởi động lại với cùng `--db flying-survey.db`. Đăng nhập lại bằng `demo_owner`, kiểm tra **1. Danh sách**, **8. Xem lịch** và **13. Lịch sử** để xác nhận dữ liệu được lưu đầy đủ trong SQLite.

## Kiểm thử và đo coverage (100% C)

Cài các gói GTK 3, Xvfb và xauth như hướng dẫn trên. Chạy từ thư mục gốc với GCC và gcov cùng phiên bản.

```bash
make test-all
cat reports/coverage/all.txt
```

Lệnh xóa bộ đếm của lần đo trước trong `build/coverage`, chạy unit test, tích hợp TCP, CLI, GUI trên Xvfb và kiểm thử tải với cùng cấu hình coverage. Test tạo cơ sở dữ liệu mẫu tạm để kiểm tra phân quyền, phân trang và thiết bị trống. Không cần tạo `demo.db` trước. Khi đo hiệu năng riêng, dùng `make load-test` để tránh chi phí ghi bộ đếm.

- `reports/coverage/all.txt` ghi số dòng thực thi và số nhánh được đi qua ít nhất một lần theo từng tệp. Dòng **Application** tính toàn bộ `src/`, gồm GUI. Dòng **Total** tính thêm `tools/embed_sql.c` và `tools/seed_demo.c`. Mã test, bộ tổng hợp báo cáo và thư viện ngoài không nằm trong mẫu số.
- `reports/coverage/all.gcov` chứa dữ liệu chi tiết của từng bản biên dịch. Bộ tổng hợp dùng đường dẫn nguồn, số dòng và chỉ số nhánh để tránh đếm trùng khi test biên dịch lại `gui.c` và `server/main.c`.
- `reports/coverage/c.txt` giữ kết quả riêng của bước `make test` trước khi chạy GUI và tải. Chạy `make test` riêng sẽ không cập nhật `all.txt`.

Chạy toàn bộ unit test, kiểm thử tích hợp TCP và đo độ phủ mã nguồn bằng `gcov`:

```bash
make test
```

- `make test-frame`: kiểm tra đóng/tách khung (chia mảnh phần đầu, chia mảnh phần thân, ghép nhiều khung, giới hạn độ dài).
- `make test-flow`: kiểm tra server `poll()`, hàng đợi `POLLOUT`, ngắt kết nối giữa khung và gửi thiếu byte (`server_short_write`).
- `make test-auth`: kiểm tra đăng ký, trùng tên, đăng nhập, đổi mật khẩu, đăng xuất, cô lập phiên và khởi động lại server.
- `make test-survey`: kiểm tra E2E giữa `bin/server` và `bin/simulator` thật (CRUD thiết bị, phân quyền, lịch bay, điều khiển từ xa, báo cáo định kỳ và bền vững SQLite).
- Báo cáo độ phủ dòng và nhánh được ghi tại `reports/coverage/c.txt`.

Đo tải nhiều thiết bị và client đồng thời bằng chương trình C:

```bash
make load-test
# Hoặc tùy chỉnh tham số:
./bin/load_survey --server ./bin/server --simulators 25 --clients 10 --duration 60
```
