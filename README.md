# PhoneCam

Biến iPhone thành webcam cho máy tính Windows 10/11 (Zoom, Teams, OBS, Meet…).
Viết mới hoàn toàn; iVCam chỉ là hình mẫu về tính năng.

```
iPhone (Swift)                          PC Windows (C++)
camera ─► VideoToolbox H.264 ─► TCP 8555 ─► FFmpeg giải mã ─► softcam (DirectShow) ─► Zoom/OBS
```

## Cấu trúc

| Thư mục | Nội dung |
|---|---|
| `ios/` | App iPhone: quay camera (AVFoundation), nén H.264 phần cứng (VideoToolbox), mở cổng TCP 8555 (Network.framework) |
| `pc/` | Chương trình nhận trên Windows: nhận luồng, giải mã (FFmpeg), đưa vào camera ảo |
| `scripts/windows/` | File .bat để đăng ký camera ảo và kết nối |
| `.github/workflows/build.yml` | Build tự động cả hai phần trên máy của GitHub |

## Giao thức (bản 0)

iPhone là máy chủ, lắng nghe TCP cổng **8555**. Khi PC kết nối, iPhone gửi luồng H.264
Annex-B thô (mỗi NAL bắt đầu bằng `00 00 00 01`, SPS/PPS đứng trước mỗi keyframe).
Không có header riêng, nên có thể xem thử bằng:

```
ffplay -fflags nobuffer -flags low_delay -f h264 tcp://IP_IPHONE:8555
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
3. Mở app PhoneCam trên iPhone (cùng mạng Wi-Fi với PC), cho phép camera và mạng cục bộ.
   Màn hình hiện IP của iPhone.
4. Chạy `2_KetNoiWiFi.bat` và nhập IP đó. Hoặc: `phonecam_receiver.exe 192.168.1.23`
5. Mở Zoom/OBS/Teams và chọn camera **PhoneCam**.

Tham số: `phonecam_receiver.exe <ip> [--port 8555] [--size 1280x720]`.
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

- Đã chạy thử: chương trình nhận (bản Linux, camera giả) nhận luồng H.264 qua TCP, giải mã và
  co ảnh vào khung 1280x720 đúng tỉ lệ, đúng màu.
- Chưa chạy được ở môi trường phát triển: build app iPhone, build Windows và camera ảo thật.
  Lần chạy GitHub Actions đầu tiên là lần kiểm tra đầu.

## Việc tiếp theo

- Kết nối USB với iPhone (qua usbmuxd của Apple, cần Apple Devices/iTunes trên PC).
- Tự tìm iPhone trong mạng (Bonjour) thay vì nhập IP.
- Giao diện Windows có xem trước, chọn độ phân giải, xoay/lật.
- Âm thanh (micro ảo), camera ảo Media Foundation cho Windows 11.

## Giấy phép bên thứ ba

- [softcam](https://github.com/tshino/softcam): MIT.
- [FFmpeg](https://ffmpeg.org): LGPL (bản build vcpkg mặc định).
