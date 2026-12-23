# PhoneCam

Biến iPhone thành webcam cho máy tính Windows 10/11 (Zoom, Teams, OBS, Meet…).
Viết mới hoàn toàn; iVCam chỉ là hình mẫu về tính năng.

```
iPhone (Swift)                              PC Windows (C++)
camera ─► VideoToolbox H.264 ─► Wi-Fi, TCP 8555 ─► FFmpeg giải mã ─► softcam (DirectShow) ─► Zoom/OBS
```

Chỉ dùng Wi-Fi, không cần cáp. PC hiện mã QR, iPhone quét bằng chính camera là kết nối.

## Cấu trúc

| Thư mục | Nội dung |
|---|---|
| `ios/` | App iPhone: quay camera (AVFoundation), quét QR, nén H.264 phần cứng (VideoToolbox), gửi qua TCP (Network.framework) |
| `pc/` | Chương trình nhận trên Windows: chờ kết nối, hiện mã QR, giải mã (FFmpeg), đưa vào camera ảo |
| `scripts/windows/` | File .bat để đăng ký camera ảo và chạy chương trình |
| `.github/workflows/build.yml` | Build tự động cả hai phần trên máy của GitHub |

## Giao thức (bản 0)

PC là máy chủ, lắng nghe TCP cổng **8555**, và hiện mã QR chứa `phonecam://IP_PC:8555`.
iPhone quét mã (hoặc nhập IP tay), kết nối tới PC rồi gửi video. iPhone nhớ PC đã dùng và tự
kết nối lại khi mở app hoặc khi rớt mạng.

**Giao thức v1**: mỗi khung hình gửi dưới dạng `[4 byte độ dài, big-endian][khung H.264 Annex-B]`,
SPS/PPS đứng trước mỗi keyframe. Nhờ có độ dài, PC luôn đọc trọn khung nên mạng chậm không làm
giải mã nửa khung.

**Chống giật (phía PC)**: luồng nhận/giải mã chạy riêng với luồng phát hình. Khung giải mã xong
vào một hàng đợi ngắn, một luồng khác phát đều đúng 30 khung/giây cho camera ảo (lặp khung cuối
nếu mạng khựng, bỏ khung cũ nếu dồn lại). Wi-Fi gửi khung theo từng đợt giật cục; cách này biến
nó thành luồng đều. Đã test với mạng giả lập giật: 30 fps đều, không có khoảng trễ nào quá 50 ms.

Để thử phía PC mà không cần iPhone, dùng `tools/test_sender.py` (cần ffmpeg):

```
python3 tools/test_sender.py <IP_PC> 8555 --bad-wifi
```

Nếu mạng chậm, iPhone bỏ khung hình và bắt đầu lại từ keyframe thay vì để độ trễ tăng dần.

## Build không cần Mac hay Visual Studio (khuyên dùng)

1. Đẩy thư mục này lên một repo GitHub (để riêng tư cũng được).
2. Vào tab **Actions**, đợi workflow `build` chạy xong (lần đầu khoảng 20–30 phút vì phải build FFmpeg).
3. Tải hai gói ở cuối trang workflow:
   - `PhoneCam-Windows`: chương trình cho PC.
   - `PhoneCam-ios-unsigned`: file `.ipa` cho iPhone, **chưa ký**.

## Cài lên iPhone

Apple không cho cài app chưa ký. Trên Windows, dùng một công cụ sideload như Sideloadly:
chọn file `PhoneCam-unsigned.ipa`, đăng nhập Apple ID, cắm iPhone qua cáp và cài.
- Với Apple ID miễn phí, app hết hạn sau 7 ngày và cần cài lại.
- Trên iPhone: Cài đặt > Cài đặt chung > Quản lý VPN & thiết bị > tin cậy Apple ID của bạn.
- iOS 16 trở lên: bật Cài đặt > Quyền riêng tư & Bảo mật > Chế độ nhà phát triển.

Nếu có máy Mac: cài XcodeGen (`brew install xcodegen`), chạy `xcodegen` trong `ios/`,
mở `PhoneCam.xcodeproj`, chọn Team của bạn và bấm Run.

## Chạy trên Windows

1. Giải nén `PhoneCam-Windows`.
2. Chạy `1_DangKyCameraAo.bat` (một lần; Windows sẽ hỏi quyền admin).
3. Chạy `2_ChayPhoneCam.bat`. Cửa sổ hiện mã QR và IP của PC.
   Lần đầu Windows Firewall sẽ hỏi: chọn **Allow** và tick **Private networks**.
4. Mở app PhoneCam trên iPhone (cùng mạng Wi-Fi với PC), cho phép camera và **mạng cục bộ**,
   rồi hướng camera vào mã QR. Không quét được thì bấm **Nhập IP**.
5. Mở Zoom/OBS/Teams và chọn camera **PhoneCam**.

**Xoay hình**: app và hình mặc định theo chiều dọc. Bấm nút **Xoay** để quay hình 90° mỗi lần;
app nhớ hướng đã chọn (chữ trên app luôn dọc). Khung hình mặc định trên PC là ngang nên hình dọc có
viền đen hai bên; muốn vừa khít thì chạy `phonecam_receiver.exe --size 720x1280`.

Tuỳ chọn thêm: `phonecam_receiver.exe [--port 8555] [--size 1280x720] [--fps 30] [--fill] [--buffer 3]`.
`--buffer` cao hơn thì mượt hơn nhưng trễ hơn một chút.

Nếu PC có nhiều card mạng (VPN, máy ảo), mã QR có thể chứa nhầm IP; khi đó nhập IP Wi-Fi tay.
Gỡ camera ảo: `GoCameraAo.bat`.

Lưu ý: softcam là camera ảo kiểu DirectShow. Zoom, Teams, OBS, Chrome, Edge… đều thấy nó.
App **Camera** của Windows và vài app UWP thì không; muốn hiện ở đó trên Windows 11 cần
thêm camera ảo Media Foundation (bước sau).

## Build thủ công trên Windows

Cần Visual Studio 2022 (Desktop development with C++), CMake và vcpkg.

```bat
git clone https://github.com/tshino/softcam third_party/softcam
msbuild third_party\softcam\softcam.sln /p:Configuration=Release /p:Platform=x64
msbuild third_party\softcam\examples\softcam_installer\softcam_installer.sln /p:Configuration=Release /p:Platform=x64
cmake -S pc -B pc/build -A x64 -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake
cmake --build pc/build --config Release
```

## Đã kiểm tra / chưa kiểm tra

- Đã chạy thử: chương trình nhận (bản Linux, camera giả) chờ kết nối, nhận luồng H.264 qua TCP,
  giải mã và co ảnh vào khung 1280x720 đúng tỉ lệ, đúng màu, cả hình ngang lẫn hình dọc. Mã QR in
  ra cửa sổ đã được giải mã lại bằng OpenCV và cho đúng địa chỉ. Chống giật đã test với mạng giả
  lập giật bằng `tools/test_sender.py --bad-wifi`: phát đều 30 fps, không có khoảng trễ nào >50 ms.
- Chưa chạy được ở môi trường phát triển: build app iPhone, build Windows và camera ảo thật.
  Lần chạy GitHub Actions đầu tiên là lần kiểm tra đầu.

## Việc tiếp theo

- Giao diện Windows thật (cửa sổ có QR lớn, xem trước, chọn độ phân giải, xoay/lật).
- Âm thanh (micro ảo), camera ảo Media Foundation cho Windows 11.

## Giấy phép bên thứ ba

- [softcam](https://github.com/tshino/softcam): MIT.
- [QR Code generator (Nayuki)](https://github.com/nayuki/QR-Code-generator): MIT, nằm trong `pc/src/qrcodegen/`.
- [FFmpeg](https://ffmpeg.org): LGPL (bản build vcpkg mặc định).
