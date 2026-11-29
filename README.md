# OS HW2 — RISC-V kfetch Kernel Module

A Linux character device driver written in C for NYCU Operating System Assignment II. The module exposes system information through `/dev/kfetch` and displays it alongside an ASCII penguin logo.

The target platform is **RISC-V Linux 6.8.0**. The module is cross-compiled inside Docker and loaded and tested in QEMU.

## Features

The hostname and a matching separator are always displayed. A bitmask selects the remaining fields, which appear in the following order:

| Field | Information | Bit |
| --- | --- | --- |
| Kernel | Kernel release | 0 |
| CPUs | Online CPUs / Present CPUs | 1 |
| CPU | Architecture name, such as `riscv64` | 2 |
| Mem | Free memory / Total memory | 3 |
| Uptime | Time since boot in whole minutes | 4 |
| Procs | Process count, including kernel task entries | 5 |

Memory values are divided by 2²⁰ and rounded down, then labeled `MB` as required by the assignment. The CPU field uses `utsname()->machine`, which reports the architecture rather than a vendor-specific processor model.

## Repository Structure

```text
.
├── Makefile
├── README.md
├── kfetch.h
└── kfetch_mod_315605021.c
```

The course-provided kernel `Image`, development kit, user-space `kfetch` utility, and initramfs are not included and must be obtained separately.

## Building

Use a Linux Docker container with `make`, `riscv64-linux-gnu-gcc`, and the course-provided Linux 6.8.0 development kit. The devkit's host tools must match the container architecture. For example, an aarch64 container requires the arm64 devkit; the compiled module still targets RISC-V.

Default directory layout:

```text
workspace/
├── linux-v6.8-devkit/
└── os-hw2-kfetch/
```

From the repository directory, run:

```sh
make
```

To use a devkit in another location, specify `KDIR`:

```sh
make KDIR=/path/to/linux-v6.8-devkit
```

The output is `kfetch_mod_315605021.ko`. To remove build artifacts:

```sh
make clean
# If you used a custom KDIR, use the same path when cleaning:
make KDIR=/path/to/linux-v6.8-devkit clean
```

Use the devkit that matches the running kernel build. A matching kernel version number alone does not guarantee module compatibility.

## QEMU Setup

The following example uses the development environment's `/work/OS_HW2` layout. Adjust the paths as needed. Start with a bootable initramfs whose `/init` mounts `/dev` as devtmpfs, `/proc`, and `/sys`.

From the repository directory inside Docker:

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

## Usage

In the QEMU guest's root shell:

```sh
insmod /kfetch_mod_315605021.ko
ls -l /dev/kfetch

/kfetch -a       # Show all information
/kfetch -c -m    # Show CPU architecture and memory
/kfetch          # Reuse the previous selection
```

| Option | Information displayed |
| --- | --- |
| `-a` | All information |
| `-r` | Kernel release |
| `-n` | CPU counts |
| `-c` | CPU architecture |
| `-m` | Memory |
| `-u` | Uptime |
| `-p` | Process count |
| `-h` | Utility usage information |

The module defaults to all fields when loaded. The mask persists across device closes until it is updated or the module is unloaded.

Unload the module and inspect kernel messages:

```sh
rmmod kfetch_mod_315605021
dmesg | tail -n 20
```

The device node `/dev/kfetch` should disappear after unloading. To exit QEMU, press `Ctrl+A`, release the keys, and then press `X`.

## Implementation

- **Device registration:** `misc_register()` registers the character device, and devtmpfs provides `/dev/kfetch`. Module cleanup calls `misc_deregister()`.
- **open / release:** Each open file receives its own read state and buffer, which are freed on release.
- **write:** `copy_from_user()` receives a binary `int`. The driver validates its size and bits before updating the global mask. Valid values range from 0 to 63; a zero mask still displays the logo, hostname, and separator. Text commands such as `echo 12` do not implement this binary protocol.
- **read:** The first read creates an output snapshot. `simple_read_from_buffer()` handles partial reads, offsets, and EOF. Subsequent reads on the same open file use that snapshot. A write invalidates that file's snapshot and resets its read position.
- **Synchronization:** A global mutex protects the mask, while a mutex in each open file's context protects its output state. A write followed by a read is not a single atomic transaction across processes, so concurrent callers may observe another process's mask selection.
- **System information:** The module uses UTS, CPU, memory, and timekeeping APIs. Process counting uses `for_each_process()` within an RCU read-side critical section.

## Validation

The following results were observed during development:

- Successful RISC-V compilation with the supplied devkit, followed by loading and unloading in QEMU.
- Automatic device creation, all six information fields, logo formatting, and persistent mask selection.
- Complete output and normal EOF when reading in 7-byte chunks.
- Basic hostname and field checks passed for 20 concurrent test processes writing their output to separate files.
- Successful cleaning, rebuilding, and building from another directory with an explicit `KDIR`.

To reproduce the partial-read check inside QEMU:

```sh
dd if=/dev/kfetch of=/tmp/kfetch-small.txt bs=7
cat /tmp/kfetch-small.txt
```

These are development checks, not a claim that all hidden course tests have passed. Memory usage, uptime, and process counts vary with system activity.
