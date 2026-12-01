# SODA-VM

SODA-VM is the debug-only paravirtual virtual machine for SODA. It is a
standalone C++ project; it does not embed or call QEMU, Bochs, VirtualBox,
KVM or another existing emulator.

## Interaction

The VM has exactly two user-facing surfaces:

- input: one text line to the SODA shell
- output: the SODA serial/shell character stream

No graphics, VGA modes, snapshots or migration are implemented.

## Boot model

SODA-VM loads an ELF image whose entry is the SODA debug-only
soda_pv_entry symbol. It skips BIOS, VGA, network, SMP and the scheduler
and initializes only:

- 64-bit flat CPU state and 4-level page tables
- UART console
- E820 boot information
- physical and virtual memory + kernel heap
- ATA PATA disk
- VFS and the normal SODA shell

The boot image is generated from the debug kernel:

    make
    make -C soda-vm clean all
    make -C soda-vm image

This creates:

    out/soda-vm.img
    out/soda-vm/libsoda_vm.so
    out/soda-vm/soda-vm
    out/soda-vm/guest.bin

## Run on Linux

Use a FAT32 data image for full read/write shell tests:

    cd out/soda-vm
    ./soda-vm ../soda-vm.img ../fat32.img

or with a script:

    printf 'help\npwd\nls\ndate\n' | ./soda-vm ../soda-vm.img ../fat32.img

The core is loaded from ./libsoda_vm.so relative to the console working
directory.

## Build for Windows

    make -C soda-vm windows

Produces PE32+ files:

    out/soda-vm/soda_vm.dll
    out/soda-vm/soda-vm.exe

The console loads soda_vm.dll from its own directory. Windows runtime testing
is left to the user; the cross build is verified.

## Current shell scope

The paravirt entry intentionally does not initialize graphics, networking, SMP,
processes or the scheduler. Commands that need those subsystems (run,
soda-desktop, scheduling commands) are outside the VM scope. Basic shell
commands work, including:

    help
    echo
    pwd
    ls
    cd
    cat
    write
    stat
    mkdir
    rename
    rm
    date
    meminfo
    vminfo
    sync

The VM boots a FAT32 data image reliably. The small FAT16 out/disk.img has an
inconsistent free-cluster geometry and is not the recommended VM data disk.

## Contract

src/include/soda-pv.h is shared by SODA and SODA-VM. The VM's CPUID leaf
0x40000000 returns the SODA/VM signature. The SODA kernel enables the debug
entry only for SODA_DEBUG builds; release builds contain an empty soda_pv
object and no paravirt entry.

## API boundary

core/vm.h is the only API between console and core. The core does not include
console headers and never reads stdin/stdout.
