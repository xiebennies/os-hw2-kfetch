# OS HW2 — RISC-V kfetch Kernel Module

NYCU Operating System 作業二：以 C 實作 Linux 字元裝置驅動程式，透過 `/dev/kfetch` 提供系統資訊，並以 ASCII 企鵝搭配文字呈現。

目標環境為 **RISC-V Linux 6.8.0**。模組在 Docker 中交叉編譯，再於 QEMU 中載入與測試。

## 功能

Hostname 與等長分隔線固定顯示，其餘資訊由 bitmask 控制，依下列順序輸出：

| 欄位 | 內容 | Bit |
| --- | --- | --- |
| Kernel | 核心版本 | 0 |
| CPUs | Online CPU 數 / Present CPU 數 | 1 |
| CPU | 架構名稱，例如 `riscv64` | 2 |
| Mem | 空閒記憶體 / 總記憶體 | 3 |
| Uptime | 開機經過的分鐘數 | 4 |
| Procs | 程序數量，包含核心執行緒對應的程序項目 | 5 |

記憶體以 bytes 除以 2²⁰、取整數後顯示為作業指定的 `MB`；CPU 欄位使用 `utsname()->machine`，並非硬體廠商的完整型號。

## 檔案

```text
.
├── Makefile
├── README.md
├── kfetch.h
└── kfetch_mod_315605021.c
```

老師提供的 kernel `Image`、devkit、使用者空間測試程式 `kfetch` 與 initramfs 不包含在此儲存庫，需另外準備。

## 建置

在 Linux Docker 容器中準備 `make`、`riscv64-linux-gnu-gcc` 與老師提供的 Linux 6.8.0 devkit。devkit 內的主機工具架構須符合容器架構；例如 aarch64 容器使用 arm64 devkit，目標模組仍為 RISC-V。

預設目錄配置：

```text
工作目錄/
├── linux-v6.8-devkit/
└── os-hw2-kfetch/
```

在儲存庫目錄執行：

```sh
make
```

若 devkit 位於其他位置，指定 `KDIR`：

```sh
make KDIR=/path/to/linux-v6.8-devkit
```

產物為 `kfetch_mod_315605021.ko`。清除編譯產物：

```sh
make clean
# 若建置時自訂 KDIR，清理時也使用相同路徑：
make KDIR=/path/to/linux-v6.8-devkit clean
```

必須使用與執行中核心相符的 devkit；僅核心版本號相同不保證模組相容。

## QEMU 測試環境

以下沿用開發時的 `/work/OS_HW2` 配置。請依實際位置調整路徑，並先準備可開機的 initramfs，其 `/init` 需掛載 `/dev`（devtmpfs）、`/proc` 與 `/sys`。

在 Docker 的儲存庫目錄執行：

```sh
cp kfetch_mod_315605021.ko /work/OS_HW2/initramfs/
cp /work/OS_HW2/kfetch /work/OS_HW2/initramfs/
chmod +x /work/OS_HW2/initramfs/kfetch

cd /work/OS_HW2/initramfs
find . -print0 | cpio --null -o -H newc | gzip > /work/OS_HW2/initramfs.cpio.gz

qemu-system-riscv64 \
  -nographic \
  -machine virt \
  -m 1024 \
  -smp 4 \
  -kernel /work/OS_HW2/Image \
  -initrd /work/OS_HW2/initramfs.cpio.gz \
  -append "console=ttyS0 loglevel=3 hostname=my-riscv-vm"
```

## 使用方式

在 QEMU 的 root shell 中執行：

```sh
insmod /kfetch_mod_315605021.ko
ls -l /dev/kfetch

/kfetch -a       # 全部資訊
/kfetch -c -m    # CPU 架構與記憶體
/kfetch          # 沿用前一次設定
```

| 選項 | 顯示內容 |
| --- | --- |
| `-a` | 全部資訊 |
| `-r` | Kernel release |
| `-n` | CPU 數量 |
| `-c` | CPU 架構名稱 |
| `-m` | 記憶體 |
| `-u` | 開機時間 |
| `-p` | 程序數量 |
| `-h` | 測試程式使用說明 |

模組載入時預設顯示全部資訊。mask 在關閉裝置後仍保留，直到再次寫入或卸載模組。

卸載模組並查看紀錄：

```sh
rmmod kfetch_mod_315605021
dmesg | tail -n 20
```

卸載後 `/dev/kfetch` 應消失。離開 QEMU：按 `Ctrl+A`，放開後按 `X`。

## 實作設計

- **裝置註冊**：使用 `misc_register()` 註冊字元裝置，配合 devtmpfs 建立 `/dev/kfetch`；卸載時呼叫 `misc_deregister()`。
- **open / release**：為每次開啟配置讀取狀態與 buffer，關閉時釋放。
- **write**：透過 `copy_from_user()` 接收一個二進位 `int`，檢查長度及合法位元後更新全域 mask。可接受值為 0–63；0 仍顯示 logo、hostname 與分隔線。不能用 `echo 12` 取代二進位整數寫入。
- **read**：第一次讀取建立輸出快照，透過 `simple_read_from_buffer()` 支援分段讀取、offset 與 EOF。同一次開啟的後續讀取沿用快照；寫入會使該檔案的快照失效並重設讀取位置。
- **同步**：全域 mutex 保護 mask，每個開啟檔案另有 mutex 保護輸出狀態。跨程序的 write → read 組合不是單一原子交易，因此並行呼叫可能讀到另一個程序設定的 mask。
- **系統資訊**：使用 UTS、CPU、記憶體與時間相關核心 API；透過 RCU 保護的 `for_each_process()` 走訪計算程序數量。

## 驗證

開發時已觀察到下列結果：

- 在提供的 devkit 下成功編譯 RISC-V 模組，並於 QEMU 載入、卸載。
- 自動建立裝置，顯示六項資訊、logo，並保留 mask 設定。
- 以每次 7 bytes 的讀取取得完整輸出並正常結束。
- 20 個並行測試程序各自輸出至獨立檔案，基本 hostname 與資訊欄位檢查通過。
- `make clean`、重新編譯，以及換目錄並指定 `KDIR` 的建置成功。

分段讀取可用以下指令重現：

```sh
dd if=/dev/kfetch of=/tmp/kfetch-small.txt bs=7
cat /tmp/kfetch-small.txt
```

這些是開發期間的基本測試，不代表已通過課程所有隱藏測資。記憶體、開機時間與程序數量會隨系統狀態變動。
