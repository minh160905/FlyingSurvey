# Flying Survey

Flying Survey là hệ thống mô phỏng điều khiển thiết bị bay khảo sát môi trường cho học phần IT4062. Server và simulator viết bằng C, dashboard viết bằng Python/Tkinter. Ba chương trình trao đổi qua TCP. Server dùng SQLite để lưu tài khoản, thiết bị, chặng bay và báo cáo.

## Cài đặt và build

Dùng Ubuntu hoặc WSL chạy Ubuntu. Chạy các lệnh sau từ thư mục gốc của repo.

```bash
sudo apt update
sudo apt install build-essential libsqlite3-dev libssl-dev python3 python3-tk
make
```

`make` tạo `bin/server` và `bin/simulator`. Quá trình build dùng Python để nhúng [schema SQLite](db/schema.sql) vào server. Dashboard cần Python 3 có Tkinter và môi trường đồ họa.

## Chạy ứng dụng

Ví dụ dưới đây dùng địa chỉ `127.0.0.1`, cổng `9000` và tệp dữ liệu `flying-survey.db`. Chạy mỗi chương trình trong một terminal riêng, từ thư mục gốc của repo.

**Terminal 1 · Server**

```bash
./bin/server --host 127.0.0.1 --port 9000 --db flying-survey.db
```

Server tự tạo schema khi mở tệp dữ liệu. Dùng cùng đường dẫn `--db` khi khởi động lại để mở lại tài khoản, thiết bị, lịch bay và báo cáo đã lưu. Để demo lại với dữ liệu trống, chọn một đường dẫn SQLite mới. Dừng server bằng `Ctrl+C`.

**Terminal 2 · Dashboard**

```bash
python3 src/client/login.py --host 127.0.0.1 --port 9000
```

Nếu chạy dashboard bằng Python trên Windows, thay `python3` bằng `python` và dùng địa chỉ server mà máy Windows truy cập được. Trên màn hình đăng nhập, có thể bấm **Gửi PING** để kiểm tra kết nối. Đăng ký, đăng nhập và tạo thiết bị mã `SIM-01` trước khi chạy simulator.

**Terminal 3 · Simulator**

```bash
./bin/simulator --host 127.0.0.1 --port 9000 --device-id SIM-01
```

`--device-id` phải khớp mã thiết bị đã tạo trên dashboard. Simulator nhận tuyến bay, thực thi lệnh bật/tắt và thiết lập tốc độ, độ cao. Nó gửi báo cáo khoảng 2 giây mỗi lần. Sau khi server khởi động lại, chạy lại simulator bằng cùng mã thiết bị để nhận tuyến đã lưu.

## Kịch bản demo nộp bài

Dùng một tệp SQLite mới cho lần demo. Tạo hai tài khoản mẫu `demo_owner` và `demo_guest` với mật khẩu riêng cho demo. Tài khoản `demo_owner` sở hữu thiết bị `SIM-01`.

### 1. Tài khoản và quản lý thiết bị

1. Đăng ký và đăng nhập bằng `demo_owner`. Có thể thử một lần với mật khẩu sai trước khi đăng nhập đúng để minh họa phản hồi xác thực.
2. Nhập mã `SIM-01` và tên `Thiết bị khảo sát`, rồi bấm **Thêm**. Dùng **Danh sách**, **Chi tiết** và **Sửa tên** để kiểm tra dữ liệu trả về từ server.
3. Tạo một thiết bị phụ `SIM-TMP`, bấm **Xóa** và kiểm tra danh sách sau khi server xác nhận.

### 2. Tạo và kiểm tra lịch bay

Chọn `SIM-01`. Nhập từng dòng ở bảng sau vào các ô **Thứ tự chặng**, **Vĩ độ** và **Kinh độ**, rồi bấm **Thêm/Sửa chặng**.

| Thứ tự | Vĩ độ | Kinh độ |
| ---: | ---: | ---: |
| 1 | 21.02875 | 105.85430 |
| 2 | 21.02900 | 105.85455 |
| 3 | 21.02880 | 105.85480 |

Bấm **Tải lịch bay** để xem ba cột theo thứ tự tăng dần. Sửa tọa độ chặng 2, xóa chặng 3 rồi thêm lại chặng 3. Sau mỗi thao tác, xác nhận bảng hiện dữ liệu đã lưu.

### 3. Điều khiển và theo dõi báo cáo

1. Chạy simulator `SIM-01` ở terminal 3. Sau vài giây, bấm **Chi tiết** và xác nhận thiết bị đã online.
2. Nhập tốc độ `12` m/s và độ cao `30` m. Bấm **Áp dụng thông số** rồi **Bật thiết bị**, chờ phản hồi thành công cho từng lệnh.
3. Đợi khoảng 8–10 giây, bấm **Báo cáo mới nhất** rồi **Lịch sử**. So sánh các bản ghi liên tiếp để quan sát GPS và độ cao thay đổi. Chọn một dòng lịch sử để xem nhiệt độ, độ ẩm, AQI, thông số hoạt động, năng lượng và quãng đường còn có thể di chuyển.
4. Bấm **Tắt thiết bị**. Sau kỳ báo cáo tiếp theo, tải lại **Báo cáo mới nhất** và xác nhận trạng thái `OFF`.

### 4. Kiểm tra phân quyền và dữ liệu sau khi khởi động lại

1. Đăng xuất khỏi `demo_owner`, đăng ký và đăng nhập bằng `demo_guest`. Nhập thủ công mã `SIM-01`, thử **Chi tiết**, **Bật thiết bị** hoặc **Lịch sử** và quan sát server báo thiếu quyền.
2. Dừng server và khởi động lại bằng đúng lệnh cùng tệp `flying-survey.db`. Đăng nhập lại bằng `demo_owner`. Kiểm tra **Danh sách**, **Tải lịch bay** và **Lịch sử** để đối chiếu dữ liệu đã lưu.
3. Chạy lại simulator `SIM-01`. Bật thiết bị và tải lại báo cáo sau vài giây để quan sát thiết bị tiếp tục nhận và bay theo tuyến đã lưu.

## Kiểm thử và số liệu nộp bài

Cài thêm công cụ để chạy bộ kiểm thử có Tkinter trên Ubuntu.

```bash
sudo apt install python3-coverage xvfb xauth
xvfb-run -a make test
```

`make test` chạy unit test C/Python và kiểm thử tích hợp TCP. `make test-flow` có ca kiểm tra truyền nhiều khung, ngắt giữa khung và gửi thiếu byte. `make test-survey` chạy server và simulator thật để kiểm tra quyền truy cập, lịch bay, điều khiển và dữ liệu SQLite sau khi khởi động lại.

| Tệp kết quả | Nội dung |
| --- | --- |
| `reports/coverage/c.txt` | Coverage dòng và nhánh của mã C. |
| `reports/coverage/python.txt` | Coverage dòng và nhánh của client Python, kèm các dòng chưa được chạy. |

Đối chiếu coverage thực đo trên bản nộp với yêu cầu **trên 90%** của môn học. Để đo tải, chạy lệnh sau sau khi đã build server.

```bash
python3 tests/load_survey.py --server ./bin/server --simulators 25 --clients 10 --duration 60
```

Kịch bản tự mở server loopback và dùng SQLite tạm. Kết quả JSON có độ trễ p50/p95/p99, tỷ lệ lỗi và số báo cáo thực tế ghi vào SQLite. Khi nộp, đính kèm số liệu thực đo theo yêu cầu của môn học và kiểm tra link repo public trong sheet.

## Giao thức và lưu trữ

- Server dùng `poll()`. Mỗi khung TCP có 4 byte đầu biểu diễn độ dài phần thân theo thứ tự byte mạng. Server giữ phần khung nhận dở và hàng đợi gửi riêng cho từng kết nối.
- Mã yêu cầu `request_id` ghép phản hồi với lệnh. Server kiểm tra phiên và quyền sở hữu, chuyển lệnh điều khiển tới simulator và trả kết quả theo xác nhận của thiết bị.
- Bảng `waypoints` lưu chặng theo thiết bị và thứ tự. Bảng `reports` lưu thời điểm đo cùng các thông số môi trường, vị trí và trạng thái hoạt động. Xóa thiết bị trên dashboard cũng xóa lịch bay và báo cáo của thiết bị đó.
