# MirrorFS – Ánh xạ thư mục ảo bằng FUSE

Đề tài 16 – Môn Hệ điều hành. MirrorFS dùng libfuse 3 để mount một thư mục có sẵn vào một mount point. Thư mục nguồn được chọn trước bằng `config.txt`. Các thao tác tại mount point được chuyển tiếp xuống file và thư mục thật ở nguồn.

## 1. Cấu trúc project

```text
MirrorFS/
├── mirrorfs.c
├── config.txt
├── Makefile
├── README.md
├── test.sh
└── demo/
    ├── source/
    │   └── test.txt
    └── mount/
```

| Thành phần | Chức năng |
| --- | --- |
| `mirrorfs.c` | Mã C gồm cấu hình, ánh xạ đường dẫn và 15 callback FUSE. |
| `config.txt` | Dòng đầu tiên chứa đường dẫn tới thư mục nguồn. |
| `Makefile` | Biên dịch và liên kết libfuse 3. |
| `test.sh` | Kiểm thử tích hợp với thư mục tạm, không sửa dữ liệu demo. |
| `demo/source` | Dữ liệu thật dùng để demo. |
| `demo/mount` | Mount point rỗng. |

## 2. Cài đặt và biên dịch

Môi trường đề xuất: Ubuntu 24.04 hoặc Ubuntu trong WSL 2. Giải nén project vào một thư mục mới trong home Linux. Chạy bằng tài khoản thông thường.

```bash
sudo apt update
sudo apt install -y build-essential pkg-config libfuse3-dev fuse3 unzip
pkg-config --modversion fuse3
ls -l /dev/fuse
```

Tại thư mục chứa `Makefile`:

```bash
make
```

Makefile dùng `pkg-config fuse3 --cflags --libs` để tìm header và liên kết thư viện. Hai macro `_GNU_SOURCE` và `FUSE_USE_VERSION` đã được khai báo trong mã C.

## 3. Cấu hình nguồn và mount

File `config.txt` mặc định:

```text
demo/source
```

Đây là đường dẫn tương đối với thư mục đang chạy chương trình. Có thể thay bằng đường dẫn tuyệt đối tới một thư mục nguồn có sẵn. Thư mục nguồn và mount point phải tách biệt, không chứa nhau. Chạy từ thư mục project để chương trình đọc đúng `config.txt`.

**Terminal 1**:

```bash
mkdir -p demo/mount
./mirrorfs demo/mount
```

Chương trình chạy foreground cho tới khi unmount. Chọn mount point rỗng. Thêm `-d` (`./mirrorfs demo/mount -d`) để libfuse in từng request kernel gửi tới (LOOKUP, OPEN, READ, WRITE...), tiện cho minh họa luồng VFS → FUSE → callback khi demo. Hai đối số dạng `./mirrorfs demo/source demo/mount` thuộc phiên bản cũ; nguồn của phiên bản này được đọc từ `config.txt`.

**Terminal 2** (cùng thư mục project):

```bash
findmnt -M "$PWD/demo/mount"
ls -l demo/mount
cat demo/mount/test.txt
cmp demo/source/test.txt demo/mount/test.txt

# Tạo, ghi và append file
printf 'Hello FUSE\n' > demo/mount/new.txt
printf 'Second line\n' >> demo/mount/new.txt
cat demo/source/new.txt

# Cắt ngắn, mở rộng và ghi đè file hiện có
truncate -s 5 demo/mount/new.txt
cat demo/source/new.txt
truncate -s 12 demo/mount/new.txt
stat -c %s demo/source/new.txt
printf 'Replaced\n' > demo/mount/new.txt

# Thời gian, quyền và dung lượng
touch demo/mount/new.txt
chmod 600 demo/mount/new.txt
stat -c '%a %y' demo/source/new.txt
df -h demo/mount

# Quản lý thư mục
mkdir demo/mount/docs
mv demo/mount/new.txt demo/mount/docs/renamed.txt
ls -l demo/source/docs
rm demo/mount/docs/renamed.txt
rmdir demo/mount/docs

# Tháo filesystem
fusermount3 -u demo/mount
```

Dùng tên file và thư mục demo mới. Các thao tác ghi, xóa và đổi tên qua mount sẽ thay đổi dữ liệu trong thư mục nguồn thật.

## 4. Kiểm thử tự động

```bash
make test
```

Script tạo một thư mục tạm gồm `source`, `mount` và `config.txt` riêng, sau đó khởi chạy binary từ thư mục tạm. Kiểm thử 15 nhóm hành vi:

- Mount, liệt kê, metadata và đọc file thường, file con, file nhị phân.
- Đổi thời gian bằng `touch`, đổi quyền bằng `chmod`, dung lượng qua `statfs`.
- Lỗi file không tồn tại và từ chối đường dẫn qua symbolic link.
- Tạo file, ghi, append, ghi theo offset, truncate, mở rộng và ghi đè.
- Tạo thư mục, đổi tên/di chuyển, không ghi đè với `mv -n`, xóa file và thư mục.
- Unmount và dọn fixture khi thành công.

Kết quả mong đợi: `All tests passed.`. Nếu có lỗi, script cố gắng tháo mount và giữ fixture/log để chẩn đoán.

## 5. Nguyên lý hoạt động

Ví dụ `rm demo/mount/docs/test.txt`: `rm` yêu cầu kernel xóa tên file. VFS nhận ra mount point thuộc FUSE. Libfuse tra bảng `ops` và gọi `fs_unlink("/docs/test.txt")`. `map_path()` ghép nguồn với đường dẫn FUSE, sau đó `unlink()` thực hiện thao tác tại thư mục nguồn.

```mermaid
flowchart TD
    A[Ứng dụng Linux] --> B[VFS và driver FUSE]
    B --> C[libfuse]
    C --> D[Callback trong mirrorfs.c]
    D --> E[map_path và syscall]
    E --> F[Thư mục nguồn]
```

`load_config()` đọc đường dẫn và dùng `realpath()` để chuẩn hóa thư mục nguồn. `map_path()` ghép `root` và `path` bằng `snprintf()`, kiểm tra độ dài, thư mục cha và loại file. `main()` kiểm tra hai cây, đăng ký callback và gọi `fuse_main()`.

| Callback FUSE | Hàm trong C | Thao tác Linux |
| --- | --- | --- |
| `getattr` | `fs_getattr` | `lstat`, `fstat` |
| `readdir` | `fs_readdir` | `opendir`, `readdir`, `closedir` |
| `open` | `fs_open` | `open` |
| `read` | `fs_read` | `pread` |
| `release` | `fs_release` | `close` |
| `create` | `fs_create` | `open` với `O_CREAT` |
| `write` | `fs_write` | `pwrite`, `write` |
| `truncate` | `fs_truncate` | `truncate`, `ftruncate` |
| `mkdir` | `fs_mkdir` | `mkdir` |
| `rmdir` | `fs_rmdir` | `rmdir` |
| `unlink` | `fs_unlink` | `unlink` |
| `rename` | `fs_rename` | `rename`, `renameat2` |
| `utimens` | `fs_utimens` | `utimensat`, `futimens` |
| `chmod` | `fs_chmod` | `chmod`, `fchmod` |
| `statfs` | `fs_statfs` | `statvfs` |

## 6. Phân công kỹ thuật cho 4 thành viên

File C đánh dấu từng phần bằng comment. Mỗi người chịu trách nhiệm hiểu, rà soát, kiểm thử, xử lý lỗi phần việc của mình và ghi lại đóng góp thực tế.

| Thành viên | Trách nhiệm | Hàm phụ trách | Đầu ra khi bảo vệ |
| --- | --- | --- | --- |
| 1 | Kiến trúc, cấu hình, ánh xạ, metadata và liệt kê | `load_config`, `map_path`, `contains`, `main`, `ops`, `fs_getattr`, `fs_readdir`, `fs_utimens`, `fs_chmod`, `fs_statfs` | Sơ đồ VFS/FUSE, giải thích mapping và mount, kết quả kiểm tra metadata/đường dẫn. |
| 2 | Quản lý file descriptor và đọc dữ liệu | `open_file`, `fs_open`, `fs_read`, `fs_release` | Sơ đồ mở–đọc–đóng, phân tích offset/EOF và kết quả đọc file. |
| 3 | Tạo, ghi và thay đổi kích thước file | `fs_create`, `fs_write`, `fs_truncate` | Phân tích flags, umask, quy trình ghi/append/truncate và đối chiếu dữ liệu trước/sau. |
| 4 | Quản lý cây thư mục và tích hợp | `fs_mkdir`, `fs_rmdir`, `fs_unlink`, `fs_rename`, tổng hợp `test.sh` | Phân tích các syscall thay đổi tên file, xử lý lỗi và báo cáo kiểm thử tích hợp. |

### Câu hỏi ôn tập

**Thành viên 1**

- Kernel space, user space, VFS và libfuse liên hệ như thế nào? Vì sao `fuse_main()` nhận bảng `ops`?
- Vì sao cần chuẩn hóa thư mục nguồn, kiểm tra mount point và ánh xạ path? `getattr` và `readdir` trả về gì?
- `config.txt`, `realpath`, `snprintf`, `lstat`, `-errno` và Makefile có vai trò gì?

**Thành viên 2**

- File descriptor khác đường dẫn thế nào? `fi->fh` lưu gì và được sử dụng ở callback nào?
- Vì sao đọc dùng `pread` và offset? EOF trả về bao nhiêu? Khi nào phải đóng FD?
- `direct_io` ảnh hưởng như thế nào tới luồng đọc/ghi?

**Thành viên 3**

- `create` khác `open` như thế nào? `O_CREAT`, `O_EXCL`, `O_APPEND`, `O_TRUNC`, mode và umask có vai trò gì?
- Phân biệt ghi theo offset, append và ghi đè. Vì sao viết bằng `pwrite` hoặc `write`?
- `truncate` và `ftruncate` khác nhau ở đâu? Vì sao phần file mở rộng có byte 0?

**Thành viên 4**

- `mkdir`, `unlink`, `rmdir` và `rename` tác động lên cấu trúc thư mục như thế nào?
- Tại sao `rmdir` chỉ xóa được thư mục rỗng? Đổi tên file có làm đổi nội dung file không?
- Khi nào cần `renameat2` và `RENAME_NOREPLACE`? Kiểm chứng thao tác tại source thế nào?

Mỗi thành viên trình bày phần code, đầu vào/đầu ra callback, syscall đang dùng, một trường hợp lỗi và kết quả kiểm thử. Các lệnh demo là bằng chứng cho phần giải thích kỹ thuật.

## 7. Phạm vi triển khai

- Hỗ trợ file thường và thư mục trong cây nguồn tin cậy, đọc–ghi cùng 15 callback.
- Chặn đường dẫn bất thường và symbolic link bằng `realpath`, `lstat`. Phiên bản dùng đường dẫn thông thường nên cần cây nguồn tin cậy, không có tác nhân đồng thời cố tình thay thế các thành phần đường dẫn hoặc mount lồng.
- Chế độ foreground và single-thread để thuận tiện học và demo. Các callback trả kết quả hoặc mã lỗi âm.
- Phiên bản này tập trung vào đề tài ánh xạ thư mục; `chown` (cần quyền root), symbolic link (`readlink`, `symlink`) và các callback `fsync`, `init` nằm ngoài phạm vi. `chmod` chỉ giữ các bit rwx; setuid/setgid/sticky bị bỏ qua.

## 8. Tài liệu tham khảo

- [libfuse](https://github.com/libfuse/libfuse) – API high-level, bảng `fuse_operations`, `fuse_main` và ví dụ `hello.c`, `passthrough.c`.
- [IBM Developer – Develop your own filesystem with FUSE](https://developer.ibm.com/articles/l-fuse/#unpack-fuse1) – nguyên lý filesystem trong user space; ý tưởng chuyển đổi đường dẫn trong `translatePath`. Ví dụ IBM dùng FUSE 2 và AFS/RPC; đề tài dùng libfuse 3 cục bộ.
- [libfuse high-level callbacks](https://libfuse.github.io/doxygen/structfuse__operations.html) – chữ ký và hành vi callback.

