# ==========================
#  KuvixOS-V2 Makefile (x86_64)
# ==========================

CC = gcc
LD = gcc
AS = nasm

BUILD  = build
ISO    = iso
KERNEL = $(BUILD)/kernel.elf
IMAGE  = KuvixOS.iso

AIO_IMG        = /home/anil/KuvixOS-V2/main/disk-aio.img
DISK_IMG       = /home/anil/KuvixOS-V2/main/disk.img
USB_IMG       := /home/anil/KuvixOS-V2/main/disk-usb.img
KMS_MNT        = /home/anil/KuvixOS-V2/mountPoint
LEGACY_KMS_MNT = /home/anil/KuvixFSMountSystem/mnt
BOOT_MNT       ?= /tmp/verify_p1

CFLAGS  = -m64 -ffreestanding -O2 -Wall -Wextra \
          -fno-pie -fno-stack-protector -fno-builtin \
          -mno-red-zone -mcmodel=kernel \
          -mno-sse -mno-sse2 -mno-mmx -mno-80387 -msoft-float \
          -nostdlib -nostartfiles \
          -Iinclude -DTIMEZONE_OFFSET=3

ASFLAGS   = -m64
NASMFLAGS = -f elf64

LDFLAGS = -m64 -T linker.ld -nostdlib -ffreestanding -fno-pie -no-pie \
	      -Wl,-no-pie -Wl,-z,noexecstack -Wl,--no-warn-rwx-segments \
	      -Wl,--no-gc-sections

LIBGCC := $(shell $(CC) $(CFLAGS) -print-libgcc-file-name)

# --- Kaynak Dosyalar ---
SRC_S = boot/boot.S
SRC_ASM = kernel/arch/x86/interrupt_entry.asm

SRC_C = \
	kernel/kmain.c \
	kernel/time.c \
	kernel/panic.c \
	kernel/printk.c \
	kernel/serial.c \
	kernel/user.c \
	kernel/vga.c \
	kernel/arch/x86/gdt.c \
	kernel/arch/x86/idt.c \
	kernel/block/block.c \
	kernel/block/blockdev.c \
	kernel/debug/debug_kbd.c \
	kernel/drivers/pci.c \
	kernel/drivers/video/fb_console.c \
	kernel/drivers/video/fb.c \
	kernel/drivers/video/gfx.c \
	kernel/drivers/video/font/font8x8_basic.c \
	kernel/drivers/video/font/font8x16_basic.c \
	kernel/drivers/ata_pio.c \
	kernel/drivers/power.c \
	kernel/drivers/vga_font.c \
	kernel/drivers/virtio_blk.c \
	kernel/exec/loader.c \
	kernel/fs/fs_init.c \
	kernel/fs/kvxfs.c \
	kernel/fs/ramfs.c \
	kernel/fs/toyfs_image.c \
	kernel/fs/toyfs.c \
	kernel/fs/vfs.c \
	kernel/memory/kmalloc.c \
	kernel/memory/stubs.c \
	kernel/system/removable.c \
	init/init.c \
	init/session.c \
	lib/commands/commands.c \
	lib/service/service_registry.c \
	lib/service/service.c \
	lib/shell/shell.c \
	lib/string/string.c \
	lib/math.c \
	lib/sha256.c

OBJS = $(SRC_S:%.S=$(BUILD)/%.o) \
	   $(SRC_ASM:%.asm=$(BUILD)/%.o) \
	   $(SRC_C:%.c=$(BUILD)/%.o)

# --- Varsayılan hedef ---
all: iso

# --- Derleme kuralları ---
$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: %.asm
	@mkdir -p $(dir $@)
	$(AS) $(NASMFLAGS) $< -o $@

$(KERNEL): $(OBJS)
	@mkdir -p $(BUILD)
	$(CC) $(LDFLAGS) -o $@ -Wl,--start-group $(OBJS) "$(LIBGCC)" -Wl,--end-group

# --- ISO üret ---
iso: $(KERNEL)
	rm -rf $(ISO)
	mkdir -p $(ISO)/boot/grub
	cp $(KERNEL) $(ISO)/boot/kernel.elf
	@echo 'set timeout=2' >  $(ISO)/boot/grub/grub.cfg
	@echo 'set default=0' >> $(ISO)/boot/grub/grub.cfg
	@echo 'insmod vbe' >> $(ISO)/boot/grub/grub.cfg
	@echo 'insmod vga' >> $(ISO)/boot/grub/grub.cfg
	@echo 'insmod video_bochs' >> $(ISO)/boot/grub/grub.cfg
	@echo 'insmod video_cirrus' >> $(ISO)/boot/grub/grub.cfg
	@echo '' >> $(ISO)/boot/grub/grub.cfg
	@echo 'menuentry "KuvixOS V2" {' >> $(ISO)/boot/grub/grub.cfg
	@echo '  set gfxmode=1920x1080x32,1280x720x32,auto' >> $(ISO)/boot/grub/grub.cfg
	@echo '  set gfxpayload=keep' >> $(ISO)/boot/grub/grub.cfg
	@echo '  multiboot2 /boot/kernel.elf' >> $(ISO)/boot/grub/grub.cfg
	@echo '  boot' >> $(ISO)/boot/grub/grub.cfg
	@echo '}' >> $(ISO)/boot/grub/grub.cfg
	grub2-mkrescue -o $(IMAGE) $(ISO)

# --- Yeni derlenen kernel.elf'i bağlı p1 (/boot) dizinine kopyala ---
install-kernel-aio: $(KERNEL)
	@if [ ! -d "$(BOOT_MNT)/boot" ]; then \
		echo "❌ HATA: $(BOOT_MNT)/boot bulunamadı. Önce p1 bölümünü $(BOOT_MNT) dizinine mount et."; \
		exit 1; \
	fi
	cp $(KERNEL) $(BOOT_MNT)/boot/kernel.elf
	@echo "✅ $(KERNEL) -> $(BOOT_MNT)/boot/kernel.elf kopyalandı."

# --- Çalıştır (ISO + disk.img) ---
run: iso
	@if mountpoint -q "$(LEGACY_KMS_MNT)"; then \
		echo "⚠️  UYARI: $(LEGACY_KMS_MNT) bağlı! Güvenlik için unmount ediliyor..."; \
		fusermount -u "$(LEGACY_KMS_MNT)" || true; \
	fi
	@if mountpoint -q "$(KMS_MNT)"; then \
		echo "⚠️  UYARI: $(KMS_MNT) bağlı! Güvenlik için unmount ediliyor..."; \
		kms -u "$(KMS_MNT)" || fusermount -u "$(KMS_MNT)" || true; \
	fi

	@if [ -f "$(DISK_IMG)" ]; then \
		chmod 666 "$(DISK_IMG)"; \
	fi

	qemu-system-x86_64 -cdrom $(IMAGE) \
		-drive file=$(DISK_IMG),format=raw,index=0,media=disk \
		-drive if=none,id=usbstick,file=$(USB_IMG),format=raw \
		-device usb-ehci,id=ehci \
		-device usb-storage,drive=usbstick,bus=ehci.0 \
		-device usb-kbd,bus=ehci.0 \
		-device usb-mouse,bus=ehci.0 \
		-boot d \
		-net nic,model=e1000 -net user \
		-rtc base=localtime \
		-m 256M -serial stdio

# --- Çalıştır (VirtIO-GPU + ISO + disk.img) ---
run-virtio-gpu: iso
	@if mountpoint -q "$(LEGACY_KMS_MNT)"; then \
		echo "⚠️  UYARI: $(LEGACY_KMS_MNT) bağlı! Güvenlik için unmount ediliyor..."; \
		fusermount -u "$(LEGACY_KMS_MNT)" || true; \
	fi
	@if mountpoint -q "$(KMS_MNT)"; then \
		echo "⚠️  UYARI: $(KMS_MNT) bağlı! Güvenlik için unmount ediliyor..."; \
		kms -u "$(KMS_MNT)" || fusermount -u "$(KMS_MNT)" || true; \
	fi

	@if [ -f "$(DISK_IMG)" ]; then \
		chmod 666 "$(DISK_IMG)"; \
	fi

	qemu-system-x86_64 -cdrom $(IMAGE) \
		-drive file=$(DISK_IMG),format=raw,index=0,media=disk \
		-drive if=none,id=usbstick,file=$(USB_IMG),format=raw \
		-device usb-ehci,id=ehci \
		-device usb-storage,drive=usbstick,bus=ehci.0 \
		-device usb-kbd,bus=ehci.0 \
		-device usb-mouse,bus=ehci.0 \
		-boot d \
		-vga none \
		-device virtio-gpu-pci,id=vgpu0 \
		-display sdl,gl=on \
		-net nic,model=e1000 -net user \
		-rtc base=localtime \
		-m 256M -serial stdio

# --- Çalıştır (MBR + GRUB + KVXFS tek disk: disk-aio.img) ---
run-aio: $(KERNEL)
	@if mountpoint -q "$(LEGACY_KMS_MNT)"; then \
		echo "⚠️  UYARI: $(LEGACY_KMS_MNT) bağlı! Güvenlik için unmount ediliyor..."; \
		fusermount -u "$(LEGACY_KMS_MNT)" || true; \
	fi
	@if mountpoint -q "$(KMS_MNT)"; then \
		echo "⚠️  UYARI: $(KMS_MNT) bağlı! Güvenlik için unmount ediliyor..."; \
		kms -u "$(KMS_MNT)" || fusermount -u "$(KMS_MNT)" || true; \
	fi

	@if [ ! -f "$(AIO_IMG)" ]; then \
		echo "❌ HATA: $(AIO_IMG) bulunamadı!"; \
		exit 1; \
	fi
	@if [ ! -f "$(USB_IMG)" ]; then \
		echo "❌ HATA: $(USB_IMG) bulunamadı!"; \
		exit 1; \
	fi
	@chmod 666 "$(AIO_IMG)"

	qemu-system-x86_64 \
		-drive file=$(AIO_IMG),format=raw,index=0,media=disk \
		-drive if=none,id=usbstick,file=$(USB_IMG),format=raw \
		-device usb-ehci,id=ehci \
		-device usb-storage,drive=usbstick,bus=ehci.0 \
		-device usb-kbd,bus=ehci.0 \
		-boot c \
		-net nic,model=e1000 -net user \
		-rtc base=localtime \
		-m 512M -serial stdio

# --- Çalıştır (VirtIO-GPU + disk-aio.img) ---
run-aio-virtio-gpu: $(KERNEL)
	@if mountpoint -q "$(LEGACY_KMS_MNT)"; then \
		echo "⚠️  UYARI: $(LEGACY_KMS_MNT) bağlı! Güvenlik için unmount ediliyor..."; \
		fusermount -u "$(LEGACY_KMS_MNT)" || true; \
	fi
	@if mountpoint -q "$(KMS_MNT)"; then \
		echo "⚠️  UYARI: $(KMS_MNT) bağlı! Güvenlik için unmount ediliyor..."; \
		kms -u "$(KMS_MNT)" || fusermount -u "$(KMS_MNT)" || true; \
	fi

	@if [ ! -f "$(AIO_IMG)" ]; then \
		echo "❌ HATA: $(AIO_IMG) bulunamadı!"; \
		exit 1; \
	fi
	@if [ ! -f "$(USB_IMG)" ]; then \
		echo "❌ HATA: $(USB_IMG) bulunamadı!"; \
		exit 1; \
	fi
	@chmod 666 "$(AIO_IMG)"

	qemu-system-x86_64 \
		-drive file=$(AIO_IMG),format=raw,index=0,media=disk \
		-drive if=none,id=usbstick,file=$(USB_IMG),format=raw \
		-device usb-ehci,id=ehci \
		-device usb-storage,drive=usbstick,bus=ehci.0 \
		-device usb-kbd,bus=ehci.0 \
		-boot c \
		-vga none \
		-device virtio-gpu-pci,id=vgpu0 \
		-display sdl,gl=on \
		-net nic,model=e1000 -net user \
		-rtc base=localtime \
		-m 512M -serial stdio

clean:
	rm -rf $(BUILD) $(ISO) $(IMAGE)

.PHONY: all iso install-kernel-aio run run-virtio-gpu run-aio run-aio-virtio-gpu clean