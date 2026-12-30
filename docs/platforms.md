# Building gccwerk

gccwerk runs on Linux with 64-bit processors. On Windows and macOS, use WSL2, a container or a virtual machine.

## Requirements

| | |
|---|---|
| Memory | 4 GB for the build. A project the size of RocksDB needs 8 GB |
| Disk | 6 GB for the build, 300 MB installed |
| Compiler | GCC 13 or newer |
| Tools | make, m4, curl, xz, bzip2, Python 3. With ccache, a repeated build is faster |

## Build script

`build.sh` downloads GCC 16.2 and mold, checks their sums, applies the patch, builds everything and tests it.

| Option | Effect |
|---|---|
| `--prefix DIR` | Install folder (`~/.local`) |
| `--work DIR` | Build folder (`work`) |
| `--host TRIPLET` | Builds for another processor |
| `--package DIR` | Also writes an archive |
| `-j N` | Threads |

`CC` and `CXX` select the compiler. The system GCC stays unchanged: the one of gccwerk is in `lib/gccwerk` of the install folder.

| System | Packages for the build |
|---|---|
| Ubuntu 24.04, Debian 13 | `apt install g++ make m4 curl xz-utils bzip2 python3` |
| Fedora | `dnf install gcc-c++ make m4 curl xz bzip2 python3 diffutils` |
| AlmaLinux and RHEL 8 to 10 | The same with `gcc-toolset-14-gcc-c++`, and `scl enable gcc-toolset-14 bash` |
| Arch Linux | `pacman -S --needed base-devel python` |
| openSUSE Tumbleweed | `zypper install gcc-c++ make m4 curl xz bzip2 python3 diffutils` |
| Alpine | `apk add bash g++ make m4 curl xz bzip2 python3 linux-headers coreutils diffutils` |

An installed gccwerk needs only the assembler and the C library of the system: `binutils` and `libc6-dev`, `glibc-devel` or `musl-dev`. Debug information (`-g`) needs binutils 2.35 or newer, which Ubuntu 20.04 and AlmaLinux 8 do not have.

## Other processors

On Ubuntu 24.04 with x86-64, `--host` builds a package for a system with another processor:

```sh
sudo apt install g++-14 g++-14-riscv64-linux-gnu
CC=gcc-14 CXX=g++-14 CROSS_VERSION=-14 ./build.sh --host riscv64-linux-gnu --prefix riscv64 --package out
```

It works for `riscv64-linux-gnu`, `powerpc64le-linux-gnu`, `s390x-linux-gnu` and `loongarch64-linux-gnu`. These packages need glibc 2.39 or newer.

## Windows

gccwerk runs in WSL2, the Linux subsystem of Windows. Install Ubuntu from PowerShell and continue there with the Ubuntu steps:

```powershell
wsl --install -d Ubuntu-24.04
```

Keep projects in the Linux file system, since access to `/mnt/c` is slow.

## macOS

[Lima](https://lima-vm.io) runs Ubuntu in a virtual machine. On a Mac with Apple silicon, that is the arm64 version.

```sh
brew install lima
limactl start --name=gccwerk --cpus=8 --memory=16 template://ubuntu-24.04
limactl shell gccwerk
```

## Automatic builds

| Workflow | Starts | Does |
|---|---|---|
| `check` | With each change of the code | Applies the patch and compiles the server for five processors |
| `packages` | By hand, and for version tags | Builds and tests the packages. A tag also gets a draft release |

```sh
gh workflow run packages.yml -f systems=x86_64-linux,aarch64-linux
gh run download --name x86_64-linux
```

The x86-64 package for glibc comes from AlmaLinux 8 and the arm64 one from AlmaLinux 9, so that they also run on newer systems. Tests for processors without a runner use QEMU.
