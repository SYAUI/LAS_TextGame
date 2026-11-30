# Makefile - SODA x86-64
CC      := gcc
ASM     := nasm
LD      := ld
OBJCOPY := objcopy
PYTHON  := python3

OUT     := out
INCLUDE := src/include
QEMU    := qemu-system-x86_64
QEMU_MEM ?= 64M
QEMU_SMP ?= 4
DEBUG   ?= 1
DEBUG_STAMP := $(OUT)/.debug-$(DEBUG)

CFLAGS  := -m64 -std=gnu11 -ffreestanding -fno-pie -nostdlib -nostdinc \
           -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables \
           -fcf-protection=none -fno-stack-clash-protection -mno-red-zone \
           -mcmodel=small -Wall -Wextra -O2 -DSODA_DEBUG=$(DEBUG)

ASMFLAGS := -f elf64
LDFLAGS  := -m elf_x86_64 -T src/linker.ld --build-id=none

USER_CFLAGS  := -m64 -std=gnu11 -ffreestanding -fno-pie -nostdlib -nostdinc \
                -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables \
                -fcf-protection=none -fno-stack-clash-protection -mno-red-zone \
                -mcmodel=large -Wall -Wextra -O2 -I$(INCLUDE) -Iuser/stb_compat
USER_LDFLAGS := -m elf_x86_64 -T user/user.ld -z max-page-size=0x1000 --build-id=none

# 按功能分类的 C 源码目录
C_DIRS := arch/x86_64 kernel lib drivers net fs mm sync sched smp process shell
ifeq ($(DEBUG),1)
C_DIRS += debug
endif
C_SRCS := $(foreach d,$(C_DIRS),$(wildcard src/$(d)/*.c))
C_OBJS := $(patsubst src/%.c,$(OUT)/obj/%.o,$(C_SRCS))

ASM_SRCS := src/arch/x86_64/entry.asm src/arch/x86_64/isr.asm \
            src/arch/x86_64/syscall.asm
ASM_OBJS := $(patsubst src/%.asm,$(OUT)/obj/%.o,$(ASM_SRCS))

AP_TRAMP     := $(OUT)/ap_trampoline.bin
AP_TRAMP_OBJ := $(OUT)/obj/ap_trampoline_blob.o

USER_OBJS := $(OUT)/obj/user_init.o $(OUT)/obj/user_hello.o $(OUT)/obj/user_crash.o \
             $(OUT)/obj/user_wm.o $(OUT)/obj/user_term.o $(OUT)/obj/user_clockapp.o \
             $(OUT)/obj/user_files.o
OBJS := $(ASM_OBJS) $(C_OBJS) $(USER_OBJS) $(AP_TRAMP_OBJ)

ARTIFACTS := $(OUT)/boot.bin \
             $(OUT)/stage2.bin \
             $(OUT)/kernel.elf \
             $(OUT)/kernel.bin \
             $(OUT)/soda.img

.PHONY: all clean distclean run run-reset run-serial debug images disk

all: $(OUT)/soda.img

images: $(OUT)/user/init.elf $(OUT)/user/vfs.elf $(OUT)/user/wm.elf \
        $(OUT)/user/term.elf $(OUT)/user/clockapp.elf $(OUT)/user/files.elf \
        $(OUT)/user/hello.sef $(OUT)/user/clockapp.sef
	$(PYTHON) tools/mkfs_images.py

# 确保默认数据盘存在，已有 disk.img 时保留用户数据
disk:
	@if [ ! -f $(OUT)/disk.img ]; then \
	    if [ ! -f $(OUT)/fat12.img ]; then $(MAKE) images; fi; \
	    cp $(OUT)/fat12.img $(OUT)/disk.img; \
	    echo "Created $(OUT)/disk.img from fat12.img"; \
	else \
	    echo "Keeping existing $(OUT)/disk.img"; \
	fi

$(OUT):
	@mkdir -p $(OUT)

$(OUT)/boot.bin: src/boot/boot.asm | $(OUT)
	$(ASM) -f bin $< -o $@

$(OUT)/stage2.bin: src/boot/stage2.asm | $(OUT)
	$(ASM) -f bin $< -o $@

$(DEBUG_STAMP):
	@mkdir -p $(OUT)
	@rm -f $(OUT)/.debug-*
	@rm -rf $(OUT)/obj/debug
	@touch $@

$(OUT)/obj/%.o: src/%.c $(DEBUG_STAMP) | $(OUT)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(INCLUDE) -c $< -o $@

$(OUT)/obj/%.o: src/%.asm $(DEBUG_STAMP) | $(OUT)
	@mkdir -p $(dir $@)
	$(ASM) $(ASMFLAGS) $< -o $@

$(AP_TRAMP): src/boot/ap_trampoline.asm | $(OUT)
	$(ASM) -f bin $< -o $@

$(AP_TRAMP_OBJ): $(AP_TRAMP)
	@mkdir -p $(dir $@)
	$(OBJCOPY) -I binary -O elf64-x86-64 -B i386:x86-64 $< $@

$(OUT)/kernel.elf: $(OBJS) src/linker.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $@

$(OUT)/user:
	@mkdir -p $(OUT)/user

$(OUT)/user/start.o: user/start.asm | $(OUT)/user
	$(ASM) -f elf64 $< -o $@

$(OUT)/user/lib.o: user/lib.c user/lib.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/init.o: user/init.c user/lib.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/hello.o: user/hello.c user/lib.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/crash.o: user/crash.c user/lib.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/vfs.o: user/vfs.c user/lib.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/init.elf: $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/init.o user/user.ld
	$(LD) $(USER_LDFLAGS) $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/init.o -o $@

$(OUT)/user/hello.elf: $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/hello.o user/user.ld
	$(LD) $(USER_LDFLAGS) $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/hello.o -o $@

$(OUT)/user/crash.elf: $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/crash.o user/user.ld
	$(LD) $(USER_LDFLAGS) $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/crash.o -o $@

$(OUT)/user/vfs.elf: $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/vfs.o user/user.ld
	$(LD) $(USER_LDFLAGS) $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/vfs.o -o $@

$(OUT)/user/libgui.o: user/libgui.c user/libgui.h $(INCLUDE)/desktop.h $(INCLUDE)/font8x16.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/icons.o: user/icons.c user/icons.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/wm.o: user/wm.c user/lib.h user/libgui.h $(INCLUDE)/desktop.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/term.o: user/term.c user/lib.h user/libgui.h $(INCLUDE)/desktop.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/clockapp.o: user/clockapp.c user/lib.h user/libgui.h $(INCLUDE)/desktop.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/files.o: user/files.c user/lib.h user/libgui.h user/icons.h user/image.h $(INCLUDE)/desktop.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/image.o: user/image.c user/image.h user/stb_image.h user/stb_compat/stddef.h user/stb_compat/string.h | $(OUT)/user
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(OUT)/user/wm.elf: $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/libgui.o $(OUT)/user/icons.o $(OUT)/user/wm.o user/user.ld
	$(LD) $(USER_LDFLAGS) $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/libgui.o $(OUT)/user/icons.o $(OUT)/user/wm.o -o $@

$(OUT)/user/term.elf: $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/libgui.o $(OUT)/user/term.o user/user.ld
	$(LD) $(USER_LDFLAGS) $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/libgui.o $(OUT)/user/term.o -o $@

$(OUT)/user/clockapp.elf: $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/libgui.o $(OUT)/user/clockapp.o user/user.ld
	$(LD) $(USER_LDFLAGS) $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/libgui.o $(OUT)/user/clockapp.o -o $@

$(OUT)/user/files.elf: $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/libgui.o $(OUT)/user/icons.o $(OUT)/user/image.o $(OUT)/user/files.o user/user.ld
	$(LD) $(USER_LDFLAGS) $(OUT)/user/start.o $(OUT)/user/lib.o $(OUT)/user/libgui.o $(OUT)/user/icons.o $(OUT)/user/image.o $(OUT)/user/files.o -o $@

$(OUT)/obj/user_init.o: $(OUT)/user/init.elf | $(OUT)
	@mkdir -p $(dir $@)
	$(OBJCOPY) -I binary -O elf64-x86-64 -B i386:x86-64 $< $@

$(OUT)/obj/user_hello.o: $(OUT)/user/hello.elf | $(OUT)
	@mkdir -p $(dir $@)
	$(OBJCOPY) -I binary -O elf64-x86-64 -B i386:x86-64 $< $@

$(OUT)/user/%.sef: $(OUT)/user/%.elf tools/mksef.py
	$(PYTHON) tools/mksef.py $< $@

$(OUT)/obj/user_crash.o: $(OUT)/user/crash.elf | $(OUT)
	@mkdir -p $(dir $@)
	$(OBJCOPY) -I binary -O elf64-x86-64 -B i386:x86-64 $< $@

$(OUT)/obj/user_wm.o: $(OUT)/user/wm.elf | $(OUT)
	@mkdir -p $(dir $@)
	$(OBJCOPY) -I binary -O elf64-x86-64 -B i386:x86-64 $< $@

$(OUT)/obj/user_term.o: $(OUT)/user/term.elf | $(OUT)
	@mkdir -p $(dir $@)
	$(OBJCOPY) -I binary -O elf64-x86-64 -B i386:x86-64 $< $@

$(OUT)/obj/user_clockapp.o: $(OUT)/user/clockapp.elf | $(OUT)
	@mkdir -p $(dir $@)
	$(OBJCOPY) -I binary -O elf64-x86-64 -B i386:x86-64 $< $@

$(OUT)/obj/user_files.o: $(OUT)/user/files.elf | $(OUT)
	@mkdir -p $(dir $@)
	$(OBJCOPY) -I binary -O elf64-x86-64 -B i386:x86-64 $< $@

$(OUT)/kernel.bin: $(OUT)/kernel.elf
	$(OBJCOPY) -O binary $< $@

$(OUT)/soda.img: $(OUT)/boot.bin $(OUT)/stage2.bin $(OUT)/kernel.bin tools/pad_image.py
	$(PYTHON) tools/pad_image.py $< $(word 2,$^) $(word 3,$^) $@

# 清理构建产物，保留 out/ 中的数据盘
clean:
	@echo "Cleaning build artifacts (keeping data files in $(OUT)/)..."
	@rm -rf $(OUT)/obj $(OUT)/user $(OUT)/imgtmp
	@rm -f $(OUT)/*.o
	@rm -f $(AP_TRAMP)
	@rm -f $(OUT)/.debug-*
	@rm -f $(OUT)/fat12.img $(OUT)/fat16.img $(OUT)/fat32.img
	@rm -f $(OUT)/mbr16.img $(OUT)/gpt32.img
	@rm -f $(OUT)/part-*.img $(OUT)/blank-*.img $(OUT)/test-exfat*.img
	@rm -f $(ARTIFACTS)
	@echo "Done. $(OUT)/disk.img is preserved."

# 彻底清理 out/，会删除 disk.img
distclean:
	@echo "WARNING: removing entire $(OUT)/ directory (including disk.img)..."
	@rm -rf $(OUT)

run: $(OUT)/soda.img disk
	@mkdir -p log
	$(QEMU) -m $(QEMU_MEM) -smp $(QEMU_SMP) -boot order=a \
	    -fda $(OUT)/soda.img \
	    -drive file=$(OUT)/disk.img,format=raw,if=ide,index=0 \
	    -netdev user,id=net0 -device e1000,netdev=net0 \
	    -vga std -serial file:log/serial.log -no-reboot

# 允许 reboot 命令触发虚拟机重启，用于复位测试
run-reset: $(OUT)/soda.img disk
	@mkdir -p log
	$(QEMU) -m $(QEMU_MEM) -smp $(QEMU_SMP) -boot order=a \
	    -fda $(OUT)/soda.img \
	    -drive file=$(OUT)/disk.img,format=raw,if=ide,index=0 \
	    -netdev user,id=net0 -device e1000,netdev=net0 \
	    -vga std -serial file:log/serial.log

# 无显示环境，串口同时作为控制台输入输出
run-serial: $(OUT)/soda.img disk
	@mkdir -p log
	$(QEMU) -m $(QEMU_MEM) -smp $(QEMU_SMP) -boot order=a \
	    -fda $(OUT)/soda.img \
	    -drive file=$(OUT)/disk.img,format=raw,if=ide,index=0 \
	    -netdev user,id=net0 -device e1000,netdev=net0 \
	    -vga std -display none -monitor none -serial stdio -no-reboot

debug: $(OUT)/soda.img disk
	@mkdir -p log
	$(QEMU) -m $(QEMU_MEM) -smp $(QEMU_SMP) -s -S -boot order=a \
	    -fda $(OUT)/soda.img \
	    -drive file=$(OUT)/disk.img,format=raw,if=ide,index=0 \
	    -netdev user,id=net0 -device e1000,netdev=net0 \
	    -vga std -serial file:log/serial.log -no-reboot -no-shutdown
