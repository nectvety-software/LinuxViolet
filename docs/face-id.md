# Face ID & Mật mã (Cài đặt)

Cài đặt hệ thống có mục **Cài đặt → Bảo mật → Face ID & Mật mã** (icon mặt
Material `face`), quản lý Face ID, mật mã mở khóa và các ứng dụng được bảo vệ.
Nguồn UI/state nằm ở `tools/shell-vq/screens_faceid.c`, dùng chung keypad PIN
với OOBE và màn hình khóa (`screens_oobe.c`). Pipeline ảnh/template thật nằm ở
`tools/faceid/` (`faceid.c`, `faceid_cli.c`) và được gọi qua
`/usr/bin/nova-faceid` (wrapper của `/usr/bin/nova-camera --faceid`).

## 0. Provider thật (camera) và provider mô phỏng

- **Provider thật (`nova-faceid`)** được dùng tự động khi `nova-faceid status`
  trả `READY`:
  - **UVC**: có `/dev/video*` driver `uvcvideo` hỗ trợ MJPEG/YUYV (webcam USB
    qua OTG) — hoạt động ngay trên kernel hiện tại.
  - **Camera trước nội bộ**: khi driver capture camera trước đã đủ, cấu hình
    `/opt/state/faceid_capture_cmd` (hoặc env `NOVA_FACEID_CAPTURE_CMD`) là một
    lệnh shell dùng biến `NOVA_FACEID_FRAME`, ghi một ảnh RGB/JPEG/PNG/PPM vào
    đường dẫn đó. `status` báo `READY backend=internal`. Hiện tại pipeline
    Spectra/camctl của violet chưa capture được camera trước nên backend này
    chưa được bật trên máy.
- **Provider mô phỏng** chỉ được dùng khi **không có backend camera nào READY**
  và chưa có template thật; UI ghi rõ `Nhà cung cấp: Mô phỏng (chưa có driver
  camera)` so với `Camera thật (...)`.
- Khi template thật (`magic NOVAFACE`) đã đăng ký, shell **không bao giờ** tự
  động mô phỏng thành công thay thế: nếu provider không sẵn sàng, màn hình khóa
  và app-gate yêu cầu mật mã dự phòng. Template mô phỏng cũ (token 64 hex) vẫn
  giữ luồng quét mô phỏng để tương thích ngược.

## 1. Màn hình chính `Face ID & Mật mã`

- **Thẻ trạng thái:** badge icon `face`, trạng thái `Đã thiết lập` /
  `Chưa thiết lập`, `Diện mạo thay thế: Đã thiết lập / Chưa thiết lập`, dòng
  nhà cung cấp (`Camera thật (nhận diện khuôn mặt)` / `Mô phỏng (chưa có
  driver camera)` / `Face ID thật - driver camera chưa sẵn sàng`); nhắc đặt
  mật mã trước nếu chưa có PIN.
- **Tạo Face ID / Đặt lại Face ID:** khi chưa đăng ký hiện *Tạo Face ID*; khi
  đã đăng ký hiện *Đặt lại Face ID*. Chưa có PIN thì mở luồng tạo PIN trước
  rồi tự động vào quét; đặt lại Face ID yêu cầu nhập PIN hiện tại.
- **Sử dụng Face ID cho:**
  - `Mở khóa điện thoại` — công tắc bật/tắt (`/opt/state/faceid_unlock`).
  - `Tự động điền mật khẩu` — công tắc bật/tắt
    (`/opt/state/faceid_autofill`).
  - `Thiết lập diện mạo thay thế` — yêu cầu PIN, quét 2 vòng, lưu
    `/opt/state/faceid_alt_template`; hiển thị `Đã thiết lập` sau khi xong.
  - `Đổi mật mã` (hoặc `Đặt mật mã` nếu chưa có) — xác minh PIN cũ → nhập PIN
    mới → xác nhận; lưu SHA-256 vào `/opt/state/pin_sha256` (cùng định dạng
    OOBE/màn hình khóa).
- **Gỡ Face ID / Gỡ mật mã:**
  - `Gỡ Face ID` (khi đã đăng ký) — yêu cầu nhập PIN hiện tại, sau đó xoá
    `faceid_template`, `faceid_alt_template`, `faceid_apps` và session xác thực;
    khoá màn hình/app-gate dùng Face ID tắt ngay, PIN vẫn giữ nguyên.
  - `Gỡ mật mã` (khi đã đặt PIN) — yêu cầu nhập PIN hiện tại rồi xoá
    `/opt/state/pin_sha256`; nếu còn Face ID thì chặn với thông báo “Hãy gỡ
    Face ID trước khi gỡ mật mã”. Sau khi gỡ, màn hình khóa/OOBE không còn mã
    4 số và chức năng Face ID cần đặt lại mật mã trước khi tạo lại.
- **Ứng dụng & truy cập:**
  - `Ứng dụng đang dùng Face ID` → màn hình danh sách ứng dụng có công tắc
    bật/tắt yêu cầu Face ID (lưu `/opt/state/faceid_apps`).
  - `Cài đặt truy cập` → công tắc `Mở khóa điện thoại`,
    `Tự động điền mật khẩu`, `Yêu cầu Face ID khi mở ứng dụng`
    (`/opt/state/faceid_app_gate`), `Tự động khóa lại khi rời ứng dụng`
    (`/opt/state/faceid_relock`), `Lá chắn bảo mật`
    (`/opt/state/faceid_shield`), `Tự che sau` (`/opt/state/shield_timeout`,
    30 giây / 1 phút / 5 phút) và lối vào danh sách ứng dụng.

## 1.1 Lá chắn bảo mật (lớp phủ che nội dung)

- Khi bật và đã có Face ID + mật mã, sau khoảng `Tự che sau` không có thao
  tác (và màn hình đang bật, không ở màn hình khoá/OOBE) shell dựng **lớp phủ
  toàn màn hình**: nền đục hoàn toàn, thẻ “Nội dung được bảo vệ”, thanh tiến
  trình quét và hai nút `Khoá máy` / `Dùng mật mã`.
- Màn hình phía dưới **không được vẽ** khi lá chắn bật (`shell_rebuild()`
  chọn `vq_build_shield()` trước mọi màn khác), nên không ai đọc được nội
  dung; trạng thái màn hình cũ giữ nguyên và hiện lại y nguyên sau khi xác
  thực thành công.
- Camera tự quét lại template đã đăng ký (`FJ_SHIELD`); khớp thì hạ lá
  chắn, không khớp thì giữ nguyên kèm nút thử lại. `Dùng mật mã` mở keypad
  4 số dùng chung; đúng mã cũng hạ lá chắn. `Khoá máy` chuyển sang màn hình
  khoá. Mọi tap/gesture bị chặn khi lá chắn đang bật.
- Sau khi hạ, có khoảng giữ bằng đúng `Tự che sau` để lá chắn không bật lại
  ngay trong lúc người dùng chưa chạm gì.
- Phím nguồn vẫn tắt/mở màn hình bình thường; nếu về màn hình khoá thì lá
  chắn tự hạ vì màn khoá đã che nội dung.

## 2. Luồng Face ID

- **Đăng ký / đặt lại / diện mạo thay thế:** màn hình quét 2 vòng (`Vòng 1/2 ·
  Nhìn thẳng`, `Vòng 2/2 · Nghiêng đầu nhẹ`) có thanh tiến trình, hai chấm
  bước.
  - **Provider thật:** shell chạy nền `nova-faceid enroll --out <tệp tạm>`;
    provider chụp 3 khung hình (camera/UVC hoặc capture command), phát hiện
    khuôn mặt (vùng da lớn nhất), kiểm tra chuyển động giữa các khung (liveness
    cơ bản), tạo template 20×20 grayscale đã histogram-equalize + chuẩn hoá
    vector, trung bình nhiều khung và ghi tệp `NOVAFACE` 416 byte (atomic
    rename, mode 0600). Shell chỉ chuyển tệp tạm vào `faceid_template` /
    `faceid_alt_template` khi tiến trình con thoát 0 và tệp hợp lệ; lỗi/timeout
    10 s báo `Không nhận diện được khuôn mặt - thử lại`.
  - **Provider mô phỏng (legacy):** tự hoàn tất sau 2×1,4 s và sinh token 64
    hex như trước. Đặt lại Face ID xoá diện mạo thay thế cũ. Rời màn hình giữa
    chừng huỷ job và thay đổi.
- **Xác thực thật:** `nova-faceid verify --template <primary> [--alt <alt>]`
  chụp 3 khung, kiểm tra liveness, so khớp cosine similarity với template
  (ngưỡng lưu trong template, mặc định `760/1000`); provider thoát 0 = match,
  1 = không khớp/liveness/no-face, 2 = thiếu template/lỗi/không có camera.
- **Mở khóa màn hình khóa:** khi đã đăng ký, công tắc `Mở khóa điện thoại`
  bật và có PIN, màn hình khóa hiện thẻ kính tối `Face ID`, icon `face`, thanh
  tiến trình quét phía trên keypad mật mã dự phòng. Provider thật chạy job
  verify nền (~1,6 s thanh tiến trình tối đa 92% tới khi con thoát); thành công
  tự về Home; thất bại hiện `Không nhận diện được - chạm để thử lại`; thiếu
  driver hiện `Face ID không sẵn sàng - nhập mật mã`. Chạm vùng Face ID để quét
  lại; nhập mật mã vẫn dùng được bất cứ lúc nào. Tắt công tắc hoặc chưa đăng
  ký thì màn hình khóa dùng keypad PIN như cũ. Template mô phỏng cũ giữ timer
  ~0,95 s như trước.
- **Khóa ứng dụng:** khi mở ứng dụng có trong danh sách và bật
  `Yêu cầu Face ID khi mở ứng dụng`, shell hiện màn hình `Face ID` với tên
  ứng dụng, chạy job verify thật (hoặc timer mô phỏng với template cũ); thành
  công mới tiếp tục `shell_launch`. Thất bại giữ màn hình gate và chạm vùng
  quét để thử lại; thiếu provider hiện thông báo dùng mật mã. Có nút
  `Dùng mật mã` chuyển sang keypad PIN dự phòng và `Huỷ` quay lại. Công tắc
  `Tự động khóa lại khi rời ứng dụng` bật: mỗi lần mở đều xác thực; tắt: xác
  thực một lần cho tới khi màn hình khóa.
- **Đổi mật mã:** xác minh PIN hiện tại (nếu có), nhập mã mới 4 chữ số, nhập
  lại xác nhận; sai mã hiện thông báo đỏ và cho nhập lại. Mật mã mới có hiệu
  lực ngay ở màn hình khóa, OOBE và Face ID.

## 3. Lưu trữ (`/opt/state`, override `NOVA_FACEID_DIR` cho test)

| Tệp | Ý nghĩa |
|---|---|
| `faceid_template` | template diện mạo chính: nhị phân `NOVAFACE` 416 B (thật) hoặc token 64 hex (mô phỏng cũ); presence = đã đăng ký Face ID |
| `faceid_alt_template` | template diện mạo thay thế (cùng định dạng) |
| `faceid_unlock` | bật/tắt mở khóa điện thoại bằng Face ID (mặc định 1) |
| `faceid_autofill` | bật/tắt xác thực Face ID cho tự động điền mật khẩu (mặc định 1) |
| `faceid_app_gate` | bật/tắt yêu cầu Face ID khi mở ứng dụng (mặc định 1) |
| `faceid_relock` | bật/tắt tự động khóa lại mỗi lần mở (mặc định 1) |
| `faceid_shield` | bật/tắt lá chắn bảo mật (mặc định 0) |
| `shield_timeout` | số giây không chạm trước khi che (15..600, mặc định 30) |
| `faceid_apps` | mỗi dòng một app id được yêu cầu Face ID |
| `pin_sha256` | băm SHA-256 của PIN 4 chữ số (dùng chung OOBE/lock) |

## 4. Giới hạn hiện tại & hướng hoàn thiện

- **Provider thật hiện có:** UVC camera qua V4L2 (webcam USB OTG) hoạt động
  ngay; backend camera trước nội bộ chờ driver capture hoàn chỉnh (khi có đủ
  driver, đặt `/opt/state/faceid_capture_cmd` là lệnh ghi ảnh vào
  `$NOVA_FACEID_FRAME`; `nova-faceid status` tự chuyển sang
  `READY backend=internal` và UI dùng provider thật không cần sửa shell).
- **Đây là face unlock 2D bằng camera**, không phải Face ID 3D/IR bảo mật:
  phát hiện mặt bằng ngưỡng màu da (YCbCr) + thành phần liên thông lớn nhất,
  template 20×20 grayscale normalized cosine; liveness chỉ kiểm tra khác biệt
  khung hình cơ bản; không chống spoof nâng cao, không so khớp trong TEE/secure
  world. Template là descriptor (không phải ảnh gốc) lưu `/opt/state` mode
  0600 nhưng chưa mã hoá; cần bảo vệ khi làm bảo mật thật.
- Khi chưa có camera backend hoặc chưa đăng ký thật, UI dùng provider mô phỏng
  và ghi rõ trên thẻ trạng thái; mật mã 4 số vẫn là fallback bắt buộc.
- `Tự động điền mật khẩu` hiện lưu công tắc trạng thái (`faceid_autofill`)
  để các thành phần UI/password field đọc; chưa có kho mật khẩu đã lưu hệ
  thống để điền tự động.
- PIN hiện là 4 chữ số băm SHA-256 không muối (cùng chuẩn OOBE cũ); nên nâng
  cấp sang PBKDF2/salt + giới hạn thử khi làm bảo mật thực tế.

## 6. Vân tay (FPC1020) trong Face ID & Mật mã

Nguồn: `tools/shell-vq/screens_faceid.c` (cầu nối `nova-fingerprint`), provider
`tools/fingerprint/` (xem `docs/fingerprint.md`).

- **Thẻ Vân tay** trong màn hình chính (dưới thẻ Face ID): icon `fingerprint`,
  tiêu đề `Vân tay`, trạng thái `Đã thêm N ngón tay` / `Chưa thiết lập`, gợi ý
  (`Cần đặt mật mã trước khi dùng vân tay` / `Dùng ngón tay để mở khóa và bảo
  vệ ứng dụng` / `Chạm cảm biến dưới màn hình để đăng ký ngón tay`), dòng nhà
  cung cấp `Nhà cung cấp: Cảm biến FPC1020 · TrustZone` hoặc `Cảm biến vân tay
  không sẵn sàng` (khi `nova-fingerprint status` không trả `READY`), các dòng:
  - `Thêm vân tay` (hoặc `Thêm ngón tay` khi đã có) — chưa có PIN thì mở luồng
    đặt mật mã trước; sau đó vào màn hình đăng ký.
  - `Gỡ vân tay` (`Xoá toàn bộ ngón tay đã đăng ký`) — yêu cầu mật mã hiện tại;
    gỡ hết template (`remove all`).
- **Màn hình đăng ký vân tay** (`FE_FINGER`, tiêu đề `Thêm vân tay`): vòng tiến
  trình theo `STEP <remaining> <status>` do provider phát (10 bước), hướng dẫn
  `Đặt ngón tay lên cảm biến` / `Nhấc tay rồi đặt lại`, rung phản hồi mỗi lần
  chạm (provider lo), đếm ngược thời gian; xong → toast `Đã thêm vân tay (N
  ngón)` và quay lại trang Face ID. Huỷ/rời màn hình → job con bị kết thúc,
  provider nhận `ERR 3 cancelled`. Provider không sẵn sàng → toast `Cảm biến vân
  tay không sẵn sàng`.
- **Sử dụng Face ID / Vân tay cho** (mục riêng, thêm công tắc
  `Mở khóa bằng vân tay`, `/opt/state/fingerprint_unlock`, mặc định 1):
  - Cổng sinh trắc chung: `vq_faceid_enrolled()` = đã có Face ID **hoặc** vân
    tay; `vq_faceid_face_enrolled()` chỉ Face ID (các hành động chỉ Face ID
    như diện mạo thay thế / đặt lại Face ID vẫn đòi Face ID).
  - **Mở khóa màn hình**: khi ô vân tay bật, thẻ sinh trắc trên màn hình khoá
    quét song song Face ID và vân tay (tiêu đề `Face ID · Vân tay` / `Vân tay` /
    `Face ID`; job riêng `nova-fingerprint verify --timeout 30000`); khớp → về
    Home; không khớp → `Không khớp - chạm để thử lại`; timeout/cancel (mã 3) →
    tự chạy lại lượt quét; provider mất → `Sinh trắc học không sẵn sàng - nhập
    mật mã`. Keypad PIN luôn dùng được.
  - **Khóa ứng dụng** (gate): cùng job verify; chỉ app có trong danh sách
    `faceid_apps` bị hỏi; thất bại `Không khớp - chạm để thử lại` / `Chạm cảm
    biến hoặc chạm màn hình để thử lại`, provider mất `Sinh trắc học không sẵn
    sàng - dùng mật mã`; `Dùng mật mã`/`Huỷ` như Face ID.
  - **Lá chắn bảo mật** (shield): cùng bộ trạng thái với gate; `Vân tay` thay
    camera khi chỉ có vân tay; icon thẻ theo provider đang bật.
  - Công tắc `Mở khóa bằng vân tay` tắt → vân tay không dùng cho màn hình
    khóa/gate/shield, nhưng template vẫn giữ và vẫn dùng làm cổng phụ của kho
    bảo mật (Files/Gallery).
- Provider fingerprint chạy song song slot job với Face ID (hai slot riêng:
  `fid_job` camera, `fp_job` vân tay) nên không cần gỡ cài đặt Face ID.
- Kiểm tra nhanh: `nova-fingerprint status` → `READY enrolled=N`,
  `nova-fingerprint list`, `nova-fingerprint enroll`, `nova-fingerprint
  remove all` (xem `docs/fingerprint.md` §5).

## 7. Kho bảo mật (nova-vault)

Mã hoá tệp/ảnh/video của người dùng bằng `nova-vault` (xem
`docs/SECURITY_DESIGN.md` §1.6 cho mật mã và giới hạn). Shell chỉ là nơi tạo /
khoá / dỡ kho và mở khoá kho khi nhập đúng PIN.

- **Mục `KHO BẢO MẬT`** trong màn hình Face ID & Mật mã:
  - `Tạo kho bảo mật` (`Mã hoá tệp, ảnh, video bằng mật mã máy`) — cần mật mã
    màn hình (xác minh PIN rồi `nova-vault init`, mật mã được truyền qua stdin,
    không qua argv); kho mới ở trạng thái đã mở.
  - `Khoá kho bảo mật` (`Khoá ngay; mở lại bằng mật mã`) — `nova-vault lock`
    (xoá khoá RAM `/run/nova-vault/key` + bản giải mã tạm); khi đang khoá hàng
    ghi `Đang khoá · mở lại bằng mật mã`.
  - `Dỡ kho bảo mật` — chỉ khi kho rỗng và đang mở; xác minh PIN rồi
    `nova-vault destroy` (xoá phong bì, mục lục, đối tượng); còn mục thì hàng
    ghi `Xuất hết mục trong kho ra Files trước khi dỡ`.
  - Dòng trạng thái dưới tiêu đề nhóm: `Mã hoá tệp, ảnh, video bằng mật mã máy`
    (chưa tạo) / `Đang khoá · nhập mật mã để mở` / `Đã mở · mở Files › Kho để
    xem` / `nova-vault không có trên máy`.
- **Mở khoá kho bằng PIN**: mọi lần nhập PIN đúng trong shell (màn hình khoá,
  app-gate, lá chắn, xác minh trong Cài đặt) gọi `vq_pin_ok_hook(pin)`: nếu kho
  đang khoá thì chạy nền `nova-vault unlock` với mật mã vừa nhập. Mở khoá màn
  hình bằng Face ID/vân tay **không** mở khoá kho (không có PIN trong tay).
- **Đổi mật mã**: khi đổi PIN thành công, `changepin <cũ> <mới>` chạy nền để
  bọc lại master key bằng mật mã mới (nếu kho đã tạo).
- **Tự khoá khi khoá máy**: mọi đường vào màn hình khoá (nút Khoá nhanh, power
  menu Ngủ, vỏ bọc lá chắn → Khoá máy, hết giờ khoá khi tắt màn hình, khởi
  động shell vào màn hình khoá) gọi `vq_vault_lock_on_lock()`: nếu kho đang mở
  thì `nova-vault lock`. Như vậy khoá giải mã RAM không sống qua một lần khoá
  màn hình.
- **Gỡ mật mã / gỡ vân tay**: còn mục trong kho thì chặn gỡ PIN (`Kho bảo mật
  còn N mục - xuất hết trước khi gỡ mật mã`).
- **Files / Gallery** (`tools/files/main.c`, `tools/gallery/main.c`):
  - Files: tab `Kho` (biểu tượng ổ khoá) hiện thẻ trạng thái (`Chưa tạo kho
    bảo mật` / `Kho bảo mật đang khoá` + nút `Mở khoá` / `Đang mở kho…`), khi
    mở hiện danh sách mục đã mã hoá (tên gốc, kích thước, ngày, biểu tượng
    khoá); nhấn mục → giải mã bản tạm trong `/run/nova-vault/tmp` để xem; giữ
    tay mục → `Xuất về thư mục Tệp` / `Xoá khỏi kho`. Giữ tay tệp thường →
    `Mã hoá vào Kho bảo mật`; chọn nhiều → nút `Mã hoá` ở thanh hành động.
  - Gallery: nút `Khoá` trong trình xem ảnh đưa ảnh vào kho (kèm ảnh thu nhỏ
    BMP 256 px); tab `Thư viện` có album `Đã khoá` (N ảnh) → lưới ảnh đã khoá
    (giải mã ảnh thu nhỏ một lần, giữ tạm trong `/run/nova-vault/thumb-*.bmp`);
    nhấn ảnh → trình xem với nút `Mở khoá` (giải mã về `/opt/state/DCIM`, xoá
    khỏi kho); giữ tay ảnh → thẻ thông tin nhanh.
  - **Cổng vào kho**: Files (khi vào tab Kho) và Gallery (khi mở `Đã khoá`)
    hỏi vân tay nếu đã đăng ký (`nova-fingerprint verify --timeout 15000`):
    Files fallback về màn hình nhập mật mã (`nova-vault unlock`), Gallery báo
    `Vân tay không khớp` / `Không dùng được cảm biến vân tay` và cho thử lại.
    Kho đang khoá (VS_LOCKED) thì chỉ mật mã mới mở được (Files hiện nút `Mở
    khoá` → page nhập mật mã; Gallery báo `Kho bảo mật đang khoá — nhập mật mã
    màn hình hoặc mở trong Tệp`). Khi app xuống nền rồi quay lại (handoff qua
    shell), cổng bị quên và lần vào sau hỏi lại vân tay.
  - Khi kho bị khoá từ nơi khác (khoá máy), Files/Gallery tự đóng danh sách và
    xoá ảnh thu nhỏ giải mã khỏi RAM/run dir.

## 5. Kiểm thử

- `bash tools/faceid/test-host.sh` → `FACEID_SELFTEST_PASS same=979
  diff=377 motion=305 threshold=760`, `FACEID_PROVIDER_HOST_OK` (enroll/verify
  ảnh tổng hợp, alternate template, liveness chặn ảnh tĩnh, template lỗi,
  capture command nội bộ).
- `SHELL_FACEID_TEST=1 /tmp/shell-host/nova-shell` →
  **`FACEID_HOST_TEST_PASS fails=0`** (luồng mô phỏng cũ + provider thật mock:
  enroll/verify, alternate, gate fail→retry, lock unlock, provider mất thì
  không mở khóa; đăng ký/đặt lại, công tắc, danh sách ứng dụng, gate bypass
  một lần, đổi PIN, parent sub-screens; lá chắn bảo mật: bật/tắt, chu kỳ
  30/60/300 giây, quét thật hạ lá chắn, nhập PIN dự phòng hạ lá chắn, khoảng
  giữ sau khi hạ).
- Build/rootfs: `build/make_rootfs.sh` rc=0; `nova-camera` (kèm `--faceid` +
  `tools/faceid`) 925.880 B static aarch64; wrapper `/usr/bin/nova-faceid`
  279 B; `/root/build/initramfs.cpio.lzma` **29.512.592 B**; chưa build
  boot/recovery, chưa flash.
- Preview host: `out/vqg-demo/shell-settings.png`,
  `shell-faceid.png`, `shell-faceid-apps.png`, `shell-faceid-access.png`,
  `shell-faceid-enroll.png`, `shell-faceid-alt.png`, `shell-faceid-pin.png`,
  `shell-faceid-gate.png`, `shell-faceid-gate-pin.png`, `shell-lock.png`
  (có Face ID), `shell-faceid-land.png`, `shell-lock-land.png`,
  `shell-shield.png`, `shell-shield-pin.png`.
- `bash tools/shell/preview.sh` rc=0.
- Build `make_rootfs.sh`, `build_boot.sh`, `make_recovery.sh` rc=0; shell mới
  hot-swap lên máy thật (`nova-shell 55742beb…`); shell đang chạy pid 699 giữ
  inode cũ nên cần restart/reboot/flash để dùng UI mới.

- Gỡ Face ID / Gỡ mật mã: `SHELL_FACEID_TEST=1 /tmp/shell-host/nova-shell` →
  **`FACEID_HOST_TEST_PASS fails=0`** (chặn gỡ mật mã khi còn Face ID, gỡ Face
  ID sau khi xác minh PIN → xoá template/alt/apps, gỡ mật mã sau khi xác minh
  PIN); preview `out/vqg-demo/shell-faceid-remove.png`; `build/make_rootfs.sh`
  rc=0 (`nova-shell` 2.119.320 B, initramfs LZMA 29.512.216 B; chưa flash).

- **Vân tay + Kho bảo mật (2027-01-01):** `SHELL_FACEID_TEST=1
  /tmp/shell-host/nova-shell` → **`FACEID_HOST_TEST_PASS fails=0`** (thêm pha
  vân tay với mock `nova-fingerprint`: status/enroll/verify/timeout/lỗi provider,
  màn hình đăng ký FE_FINGER, công tắc `Mở khóa bằng vân tay`, cổng màn hình
  khoá/gate/shield bằng vân tay; pha kho bảo mật với mock `nova-vault`: INIT →
  tạo → khoá → PIN mở lại → chặn dỡ/gỡ PIN khi còn mục → đổi PIN gọi
  `changepin <cũ> <mới>` → `vq_vault_lock_on_lock()` khi khoá máy → PIN mới mở
  lại → dỡ kho). Preview mới: `out/vqg-demo/shell-fingerprint-enroll.png`,
  `shell-faceid.png` có thẻ Vân tay + mục KHO BẢO MẬT.
- **Files** (`bash tools/files/preview.sh`; `NOVA_PREVIEW_TEST=1
  ./out/files-preview-bin`): `SELECT_TEST: 27/27 passed` (thêm slot `Mã hoá` ở
  vị trí 4, Xoá ở slot 5), `VAULT_TEST: 56/56 passed` (kho INIT → tạo bằng
  nova-vault thật → khoá → thẻ khoá + nút `Mở khoá` → sai/đúng PIN → mã hoá 1
  tệp từ menu → xuất về thư mục Tệp (giữ mục trong kho) → mã hoá nhiều mục →
  xoá khỏi kho → forgot gate → khoá lại). Preview mới:
  `out/files-preview/files_vault_{init,locked,list,ctx,pin}.png`.
- **Gallery** (`bash tools/gallery/preview.sh`; `NOVA_PREVIEW_TEST=1
  ./out/gallery-preview-bin`): `GALLERY_VAULT_TEST: 24/24 passed` (khoá ảnh từ
  viewer → nguồn bị xoá, ảnh thu nhỏ BMP giải mã được trong album `Đã khoá` →
  mở trình xem kho → `Mở khoá` trả ảnh về DCIM và gỡ khỏi kho → khoá kho thì
  album đóng). Preview mới: `out/gallery-preview/gallery_{grid,library,locked_album,vault_viewer,fp_overlay}.png`.
- **nova-vault**: `out/vault/nova-vault selftest` → `VAULT_SELFTEST_PASS
  fails=0` (vector RFC 8439 §2.3.2/2.4.2/2.5.2/2.8.2, SHA-256/HMAC/HKDF/PBKDF2,
  roundtrip init→add(--thumb)→lock→sai PIN→unlock→extract→sửa ciphertext→
  changepin→remove→destroy, thêm kiểm ảnh thu nhỏ `.nvt` giải mã khớp byte).
- **Build**: `bash build/make_rootfs.sh` rc=0 (rootfs có
  `/usr/bin/nova-fingerprint` 89.192 B, `/usr/bin/nova-fptouch ->
  nova-fingerprint`, `/usr/bin/nova-vault` 104.480 B, `nova-shell` 2.316.296 B,
  `nova-files` 991.592 B, `nova-gallery` 860.392 B; `initramfs.cpio.lzma`
  23.576.576 B). `tmp/build-shell-arm64.sh` + `tmp/build-apps-arm64.sh` dựng
  cùng binary cho hot-swap (`nova-shell 57fc4b1b…`, `nova-files 0eeeb76e…`,
  `nova-gallery cc454b9d…`, `nova-vault 8c78f38a…`, `nova-fingerprint
  5bca126d…`). Máy native đã thử `NATIVE_GUI=1 build/build_native_initramfs.sh`:
  stage có `[service.fingerprint]` + các binary mới; script dừng ở khối AI có
  sẵn (`tools/nova-ai/llama-server.sh` không có trong repo) — lỗi có trước,
  chưa sửa ở đây; chưa build/không flash boot native mới.
- **Máy thật (hot-swap, chưa flash)**: đã cài 5 binary + symlink
  `/usr/bin/nova-fptouch -> nova-fingerprint` từ `/opt/state/*.bin`;
  `nova-fingerprint status` → `READY enrolled=0`; `nova-vault status` → `INIT
  n=0`; chưa đăng ký vân tay (cần người dùng chạm cảm biến) nên enroll/verify
  thật và luồng UI bằng ngón tay chờ kiểm trên máy. Lưu ý vận hành: sau khi
  reboot, `/usr/bin` trở về ảnh đã flash (không có nova-fingerprint/vault/bản
  shell mới) → chạy lại `tmp/hotswap_fp.sh` (đọc `/opt/state/*.bin`). Đừng
  restart shell khi Firefox/Xorg đang giữ màn hình (shell mới có thể kẹt D trong
  `open(/dev/dri/card0)`); khởi động lại máy bằng `echo b > /proc/sysrq-trigger`
  (busybox `reboot` không có tác dụng trên máy này).
