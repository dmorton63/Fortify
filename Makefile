.PHONY: all build-kernel build-kernel-stress limine-binaries image image-stress usb-image usb-image-stress usb-image-diagnostic test-boot-diagnostics test-mmio-mapping test-memory-memmap test-pci test-vfs test-process test-process-user-smoke test-renderer test-security test-cursor run run-share run-stress clean FORCE

CLANG ?= clang++
HOST_CXX ?= c++
LD ?= ld.lld
QEMU ?= qemu-system-x86_64
QEMU_NET_ENABLE ?= 0
QEMU_NET_DEVICE ?= e1000
QEMU_NET_FLAGS_ENABLED := -netdev user,id=net0 -device $(QEMU_NET_DEVICE),netdev=net0
QEMU_NET_FLAGS_DISABLED :=
QEMU_EXIT_DEVICE_ENABLE ?= 1
QEMU_EXIT_DEVICE_FLAGS_ENABLED := -device isa-debug-exit,iobase=0xf4,iosize=0x04
QEMU_EXIT_DEVICE_FLAGS_DISABLED :=
QEMU_DISPLAY_FLAGS ?= -display sdl,show-cursor=off
QEMU_GPU_ENABLE ?= 0
QEMU_GPU_FLAGS_ENABLED := -vga vmware
QEMU_GPU_FLAGS_DISABLED :=
QEMU_EXTRA_FLAGS ?=
QEMU_SERIAL_INPUT ?=
QEMU_SERIAL_INPUT_DELAY ?= 6
QEMU_SERIAL_CHAR_DELAY ?= 0.02
DISPLAY_LOGS ?= 0
DISPLAY_INFO_LOGS ?= 0
BOOT_DIAGNOSTICS ?= 0
FS_MOCK_READER ?= 0
SHARE_README_BRIDGE ?= 0
QEMU_SHARE_ENABLE ?= 0
QEMU_SHARE_PATH ?= $(abspath shared)
QEMU_SHARE_TAG ?= fortifyshare
SHARE_README_FILE ?=
SHARE_CMD_FILE ?=
QEMU_SHARE_FLAGS_ENABLED := -fsdev local,id=fsdev0,path=$(QEMU_SHARE_PATH),security_model=none -device virtio-9p-pci,fsdev=fsdev0,mount_tag=$(QEMU_SHARE_TAG)
QEMU_SHARE_FLAGS_DISABLED :=
ifeq ($(QEMU_NET_ENABLE),1)
QEMU_NET_FLAGS := $(QEMU_NET_FLAGS_ENABLED)
else
QEMU_NET_FLAGS := $(QEMU_NET_FLAGS_DISABLED)
endif
ifeq ($(QEMU_SHARE_ENABLE),1)
QEMU_SHARE_FLAGS := $(QEMU_SHARE_FLAGS_ENABLED)
else
QEMU_SHARE_FLAGS := $(QEMU_SHARE_FLAGS_DISABLED)
endif
ifeq ($(QEMU_EXIT_DEVICE_ENABLE),1)
QEMU_EXIT_DEVICE_FLAGS := $(QEMU_EXIT_DEVICE_FLAGS_ENABLED)
else
QEMU_EXIT_DEVICE_FLAGS := $(QEMU_EXIT_DEVICE_FLAGS_DISABLED)
endif
ifeq ($(QEMU_GPU_ENABLE),1)
QEMU_GPU_FLAGS := $(QEMU_GPU_FLAGS_ENABLED)
else
QEMU_GPU_FLAGS := $(QEMU_GPU_FLAGS_DISABLED)
endif
XORRISO ?= xorriso
LIMINE_DEPLOY ?= limine-deploy
LIMINE_REPO ?= https://github.com/limine-bootloader/limine.git

BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj
ISO_ROOT := $(BUILD_DIR)/iso-root
KERNEL_OUT := $(BUILD_DIR)/fortify.elf
ISO_OUT := $(BUILD_DIR)/fortify.iso
USB_ISO_OUT := $(BUILD_DIR)/fortify-usb.iso
LINKER_SCRIPT := $(BUILD_DIR)/linker.ld
LIMINE_DIR := $(abspath $(BUILD_DIR)/limine)
LIMINE_BINARIES ?= $(abspath $(BUILD_DIR)/limine-binaries)
GENERATED_DIR := $(BUILD_DIR)/generated
SHARE_README_HEADER := $(GENERATED_DIR)/share_readme_blob.h
SHARE_CMD_HEADER := $(GENERATED_DIR)/share_cmd_blob.h
BUILD_CONFIG_STAMP := $(GENERATED_DIR)/build_config.stamp

CPP_SOURCES := $(shell find src -type f -name '*.cpp' | sort)
ASM_SOURCES := $(shell find src -type f -name '*.S' | sort)
OBJECTS := $(patsubst src/%.cpp,$(OBJ_DIR)/%.o,$(CPP_SOURCES)) $(patsubst src/%.S,$(OBJ_DIR)/%.o,$(ASM_SOURCES))

CPPFLAGS := -Iinclude -I$(GENERATED_DIR) -DFORTIFY_DISPLAY_LOGS=$(DISPLAY_LOGS) -DFORTIFY_FS_MOCK_READER=$(FS_MOCK_READER) -DFORTIFY_SHARE_README_BRIDGE=$(SHARE_README_BRIDGE) -DFORTIFY_QEMU_SHARE_ENABLE=$(QEMU_SHARE_ENABLE) -DFORTIFY_QEMU_SHARE_TAG=\"$(QEMU_SHARE_TAG)\"
CPPFLAGS += -DFORTIFY_DISPLAY_INFO_LOGS=$(DISPLAY_INFO_LOGS)
CPPFLAGS += -DFORTIFY_BOOT_DIAGNOSTICS=$(BOOT_DIAGNOSTICS)
CXXFLAGS := \
	-target x86_64-unknown-none \
	-ffreestanding \
	-fno-stack-protector \
	-fno-pic \
	-mcmodel=kernel \
	-mno-red-zone \
	-mno-mmx \
	-mno-sse \
	-mno-sse2 \
	-mno-avx \
	-mno-avx2 \
	-Wall \
	-Wextra \
	-O2 \
	-fno-exceptions \
	-fno-rtti \
	-fno-use-cxa-atexit \
	-fno-threadsafe-statics \
	-fno-aligned-allocation
ASMFLAGS := \
	-target x86_64-unknown-none \
	-ffreestanding \
	-fno-pic \
	-mno-red-zone
LDFLAGS := -nostdlib -z max-page-size=0x1000 -T $(LINKER_SCRIPT)
STRESS_CPPFLAGS := $(CPPFLAGS) -DFORTIFY_AP_STRESS=1
SHARED_LIMINE_BINARIES := $(abspath build/limine-binaries)
AP_STRESS ?= 0
ifeq ($(AP_STRESS),1)
CPPFLAGS += -DFORTIFY_AP_STRESS=1
endif

all: build-kernel

build-kernel: $(KERNEL_OUT)

build-kernel-stress:
	@$(MAKE) BUILD_DIR=build-stress LINKER_SCRIPT=build/linker.ld AP_STRESS=1 LIMINE_BINARIES='$(SHARED_LIMINE_BINARIES)' build-kernel

$(KERNEL_OUT): $(OBJECTS) $(LINKER_SCRIPT)
	@$(LD) $(LDFLAGS) -o $@ $(OBJECTS)
	@echo "Built kernel: $@"

$(SHARE_README_HEADER): FORCE
	@mkdir -p "$(GENERATED_DIR)"
	@if [ "$(SHARE_README_BRIDGE)" = "1" ]; then \
		share_readme_file="$(SHARE_README_FILE)"; \
		if [ -z "$$share_readme_file" ]; then \
			if [ -f "$(QEMU_SHARE_PATH)/README.TXT" ]; then \
				share_readme_file="$(QEMU_SHARE_PATH)/README.TXT"; \
			elif [ -f "$(QEMU_SHARE_PATH)/README.txt" ]; then \
				share_readme_file="$(QEMU_SHARE_PATH)/README.txt"; \
			elif [ -f "$(QEMU_SHARE_PATH)/readme.txt" ]; then \
				share_readme_file="$(QEMU_SHARE_PATH)/readme.txt"; \
			elif [ -f "$(QEMU_SHARE_PATH)/README.md" ]; then \
				share_readme_file="$(QEMU_SHARE_PATH)/README.md"; \
			elif [ -f "$(QEMU_SHARE_PATH)/readme.md" ]; then \
				share_readme_file="$(QEMU_SHARE_PATH)/readme.md"; \
			elif [ -f "$(CURDIR)/README.TXT" ]; then \
				share_readme_file="$(CURDIR)/README.TXT"; \
			elif [ -f "$(CURDIR)/README.txt" ]; then \
				share_readme_file="$(CURDIR)/README.txt"; \
			elif [ -f "$(CURDIR)/readme.txt" ]; then \
				share_readme_file="$(CURDIR)/readme.txt"; \
			elif [ -f "$(CURDIR)/README.md" ]; then \
				share_readme_file="$(CURDIR)/README.md"; \
			elif [ -f "$(CURDIR)/readme.md" ]; then \
				share_readme_file="$(CURDIR)/readme.md"; \
			fi; \
		fi; \
		if [ -n "$$share_readme_file" ] && [ -f "$$share_readme_file" ]; then \
			python3 -c 'import pathlib,sys;src=pathlib.Path(sys.argv[1]);dst=pathlib.Path(sys.argv[2]);data=src.read_bytes()[:4096];rows=[data[i:i+12] for i in range(0,len(data),12)];lines=["#ifndef FORTIFY_SHARE_README_BLOB_H","#define FORTIFY_SHARE_README_BLOB_H","",f"static const unsigned char fortify_share_readme_blob[{max(1,len(data))}] = {{"];lines.extend(["    0x00,"] if len(data)==0 else ["    "+", ".join(f"0x{b:02x}" for b in row)+"," for row in rows]);lines.extend(["};",f"static const unsigned int fortify_share_readme_blob_len = {len(data)}U;","","#endif"]);dst.write_text("\n".join(lines)+"\n",encoding="utf-8")' "$$share_readme_file" "$(SHARE_README_HEADER)"; \
			echo "Prepared shared README bridge blob from $$share_readme_file"; \
		else \
			echo "Warning: SHARE_README_BRIDGE=1 but no README file found under $(QEMU_SHARE_PATH) or $(CURDIR). Bridge blob will be empty."; \
			printf '%s\n' \
				'#ifndef FORTIFY_SHARE_README_BLOB_H' \
				'#define FORTIFY_SHARE_README_BLOB_H' \
				'' \
				'static const unsigned char fortify_share_readme_blob[1] = {0x00};' \
				'static const unsigned int fortify_share_readme_blob_len = 0U;' \
				'' \
				'#endif' > "$(SHARE_README_HEADER)"; \
		fi; \
	else \
		printf '%s\n' \
			'#ifndef FORTIFY_SHARE_README_BLOB_H' \
			'#define FORTIFY_SHARE_README_BLOB_H' \
			'' \
			'static const unsigned char fortify_share_readme_blob[1] = {0x00};' \
			'static const unsigned int fortify_share_readme_blob_len = 0U;' \
			'' \
			'#endif' > "$(SHARE_README_HEADER)"; \
	fi

$(SHARE_CMD_HEADER): FORCE
	@mkdir -p "$(GENERATED_DIR)"
	@if [ "$(SHARE_README_BRIDGE)" = "1" ]; then \
		share_cmd_file="$(SHARE_CMD_FILE)"; \
		if [ -z "$$share_cmd_file" ]; then \
			if [ -f "$(QEMU_SHARE_PATH)/FS-TEST.CMD" ]; then \
				share_cmd_file="$(QEMU_SHARE_PATH)/FS-TEST.CMD"; \
			elif [ -f "$(QEMU_SHARE_PATH)/fs-test.cmd" ]; then \
				share_cmd_file="$(QEMU_SHARE_PATH)/fs-test.cmd"; \
			elif [ -f "$(CURDIR)/FS-TEST.CMD" ]; then \
				share_cmd_file="$(CURDIR)/FS-TEST.CMD"; \
			elif [ -f "$(CURDIR)/fs-test.cmd" ]; then \
				share_cmd_file="$(CURDIR)/fs-test.cmd"; \
			fi; \
		fi; \
		if [ -n "$$share_cmd_file" ] && [ -f "$$share_cmd_file" ]; then \
			python3 -c 'import pathlib,sys;src=pathlib.Path(sys.argv[1]);dst=pathlib.Path(sys.argv[2]);data=src.read_bytes()[:256];rows=[data[i:i+12] for i in range(0,len(data),12)];lines=["#ifndef FORTIFY_SHARE_CMD_BLOB_H","#define FORTIFY_SHARE_CMD_BLOB_H","",f"static const unsigned char fortify_share_cmd_blob[{max(1,len(data))}] = {{"];lines.extend(["    0x00,"] if len(data)==0 else ["    "+", ".join(f"0x{b:02x}" for b in row)+"," for row in rows]);lines.extend(["};",f"static const unsigned int fortify_share_cmd_blob_len = {len(data)}U;","","#endif"]);dst.write_text("\n".join(lines)+"\n",encoding="utf-8")' "$$share_cmd_file" "$(SHARE_CMD_HEADER)"; \
			echo "Prepared shared command bridge blob from $$share_cmd_file"; \
		else \
			printf '%s\n' \
				'#ifndef FORTIFY_SHARE_CMD_BLOB_H' \
				'#define FORTIFY_SHARE_CMD_BLOB_H' \
				'' \
				'static const unsigned char fortify_share_cmd_blob[1] = {0x00};' \
				'static const unsigned int fortify_share_cmd_blob_len = 0U;' \
				'' \
				'#endif' > "$(SHARE_CMD_HEADER)"; \
		fi; \
	else \
		printf '%s\n' \
			'#ifndef FORTIFY_SHARE_CMD_BLOB_H' \
			'#define FORTIFY_SHARE_CMD_BLOB_H' \
			'' \
			'static const unsigned char fortify_share_cmd_blob[1] = {0x00};' \
			'static const unsigned int fortify_share_cmd_blob_len = 0U;' \
			'' \
			'#endif' > "$(SHARE_CMD_HEADER)"; \
	fi

$(BUILD_CONFIG_STAMP): FORCE
	@mkdir -p "$(GENERATED_DIR)"
	@tmp_file="$(BUILD_CONFIG_STAMP).tmp"; \
	printf '%s\n' \
		"FORTIFY_DISPLAY_LOGS=$(DISPLAY_LOGS)" \
		"FORTIFY_DISPLAY_INFO_LOGS=$(DISPLAY_INFO_LOGS)" \
		"FORTIFY_BOOT_DIAGNOSTICS=$(BOOT_DIAGNOSTICS)" \
		"FORTIFY_FS_MOCK_READER=$(FS_MOCK_READER)" \
		"FORTIFY_SHARE_README_BRIDGE=$(SHARE_README_BRIDGE)" \
		"FORTIFY_QEMU_SHARE_ENABLE=$(QEMU_SHARE_ENABLE)" \
		"FORTIFY_QEMU_SHARE_TAG=$(QEMU_SHARE_TAG)" > "$$tmp_file"; \
	if [ -f "$(BUILD_CONFIG_STAMP)" ] && cmp -s "$$tmp_file" "$(BUILD_CONFIG_STAMP)"; then \
		rm -f "$$tmp_file"; \
	else \
		mv "$$tmp_file" "$(BUILD_CONFIG_STAMP)"; \
	fi

$(OBJ_DIR)/%.o: src/%.cpp $(SHARE_README_HEADER) $(SHARE_CMD_HEADER) $(BUILD_CONFIG_STAMP)
	@mkdir -p $(dir $@)
	@$(CLANG) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR)/%.o: src/%.S
	@mkdir -p $(dir $@)
	@$(CLANG) $(CPPFLAGS) $(ASMFLAGS) -c $< -o $@

limine-binaries:
	@set -e; \
	if [ -f "$(LIMINE_BINARIES)/limine-bios.sys" ] && \
		[ -f "$(LIMINE_BINARIES)/limine-bios-cd.bin" ] && \
		[ -f "$(LIMINE_BINARIES)/limine-uefi-cd.bin" ] && \
		[ -f "$(LIMINE_BINARIES)/BOOTX64.EFI" ] && \
		[ -f "$(LIMINE_BINARIES)/BOOTIA32.EFI" ]; then \
		echo "Using existing Limine binaries from $(LIMINE_BINARIES)"; \
	else \
		if [ ! -d "$(LIMINE_DIR)/.git" ]; then \
			echo "Cloning Limine into $(LIMINE_DIR)"; \
			git clone --depth 1 "$(LIMINE_REPO)" "$(LIMINE_DIR)"; \
		fi; \
		if [ ! -f "$(LIMINE_DIR)/Makefile" ]; then \
			echo "Bootstrapping Limine build system"; \
			cd "$(LIMINE_DIR)" && ./bootstrap; \
		fi; \
		cd "$(LIMINE_DIR)" && ./configure \
			--enable-bios \
			--enable-bios-cd \
			--enable-uefi-x86-64 \
			--enable-uefi-ia32 \
			--enable-uefi-cd; \
		$(MAKE) -C "$(LIMINE_DIR)"; \
		mkdir -p "$(LIMINE_BINARIES)"; \
		cp "$(LIMINE_DIR)/bin/limine-bios.sys" "$(LIMINE_BINARIES)/limine-bios.sys"; \
		cp "$(LIMINE_DIR)/bin/limine-bios-cd.bin" "$(LIMINE_BINARIES)/limine-bios-cd.bin"; \
		cp "$(LIMINE_DIR)/bin/limine-uefi-cd.bin" "$(LIMINE_BINARIES)/limine-uefi-cd.bin"; \
		cp "$(LIMINE_DIR)/bin/BOOTX64.EFI" "$(LIMINE_BINARIES)/BOOTX64.EFI"; \
		cp "$(LIMINE_DIR)/bin/BOOTIA32.EFI" "$(LIMINE_BINARIES)/BOOTIA32.EFI"; \
		cp "$(LIMINE_DIR)/bin/limine" "$(LIMINE_BINARIES)/limine-deploy"; \
		echo "Prepared Limine binaries in $(LIMINE_BINARIES)"; \
	fi

image: build-kernel limine-binaries
	@command -v $(XORRISO) >/dev/null 2>&1 || { echo "$(XORRISO) is required for ISO creation."; exit 1; }
	@mkdir -p "$(ISO_ROOT)/boot" "$(ISO_ROOT)/EFI/BOOT"
	@cp "$(KERNEL_OUT)" "$(ISO_ROOT)/boot/fortify.elf"
	@cp "boot/limine.conf" "$(ISO_ROOT)/boot/limine.conf"
	@cp "$(LIMINE_BINARIES)/limine-bios.sys" "$(ISO_ROOT)/boot/limine-bios.sys"
	@cp "$(LIMINE_BINARIES)/limine-bios-cd.bin" "$(ISO_ROOT)/boot/limine-bios-cd.bin"
	@cp "$(LIMINE_BINARIES)/limine-uefi-cd.bin" "$(ISO_ROOT)/boot/limine-uefi-cd.bin"
	@cp "$(LIMINE_BINARIES)/BOOTX64.EFI" "$(ISO_ROOT)/EFI/BOOT/BOOTX64.EFI"
	@cp "$(LIMINE_BINARIES)/BOOTIA32.EFI" "$(ISO_ROOT)/EFI/BOOT/BOOTIA32.EFI"
	@$(XORRISO) -as mkisofs \
		-b boot/limine-bios-cd.bin \
		-no-emul-boot \
		-boot-load-size 4 \
		-boot-info-table \
		--efi-boot boot/limine-uefi-cd.bin \
		-efi-boot-part \
		--efi-boot-image \
		--protective-msdos-label \
		"$(ISO_ROOT)" \
		-o "$(ISO_OUT)"
	@if command -v "$(LIMINE_DEPLOY)" >/dev/null 2>&1; then \
		if "$(LIMINE_DEPLOY)" --help 2>/dev/null | grep -q "bios-install"; then \
			"$(LIMINE_DEPLOY)" bios-install "$(ISO_OUT)"; \
		else \
			"$(LIMINE_DEPLOY)" "$(ISO_OUT)"; \
		fi; \
	elif [ -x "$(LIMINE_BINARIES)/limine-deploy" ]; then \
		if "$(LIMINE_BINARIES)/limine-deploy" --help 2>/dev/null | grep -q "bios-install"; then \
			"$(LIMINE_BINARIES)/limine-deploy" bios-install "$(ISO_OUT)"; \
		else \
			"$(LIMINE_BINARIES)/limine-deploy" "$(ISO_OUT)"; \
		fi; \
	else \
		echo "Warning: limine-deploy not found in PATH or $(LIMINE_BINARIES). Skipping limine deploy step."; \
	fi
	@echo "Built image: $(ISO_OUT)"

image-stress:
	@$(MAKE) BUILD_DIR=build-stress LINKER_SCRIPT=build/linker.ld AP_STRESS=1 LIMINE_BINARIES='$(SHARED_LIMINE_BINARIES)' image

usb-image: image
	@cp "$(ISO_OUT)" "$(USB_ISO_OUT)"
	@echo "Built USB-bootable image: $(USB_ISO_OUT)"

usb-image-stress: image-stress
	@cp "$(ISO_OUT)" "$(USB_ISO_OUT)"
	@echo "Built USB-bootable stress image: $(USB_ISO_OUT)"

usb-image-diagnostic:
	@$(MAKE) BUILD_DIR=build-diagnostic LINKER_SCRIPT=build/linker.ld \
		LIMINE_BINARIES='$(SHARED_LIMINE_BINARIES)' BOOT_DIAGNOSTICS=1 \
		DISPLAY_LOGS=1 DISPLAY_INFO_LOGS=1 AP_STRESS=0 usb-image

test-mmio-mapping:
	@mkdir -p build/tests
	@$(HOST_CXX) -std=c++17 -Wall -Wextra -Werror -g \
		-fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude \
		-DFORTIFY_MMIO_HOST_TEST=1 tests/mmio_mapping_test.cpp \
		src/systems/memory/mmio.cpp -o build/tests/mmio-mapping
	@ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 build/tests/mmio-mapping

test-memory-memmap:
	@mkdir -p build/tests
	@$(HOST_CXX) -std=c++17 -Wall -Wextra -Werror -g \
		-fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude \
		tests/memory_memmap_test.cpp src/systems/memory/memory.cpp -o build/tests/memory-memmap
	@ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 build/tests/memory-memmap

test-pci:
	@mkdir -p build/tests
	@$(HOST_CXX) -std=c++17 -Wall -Wextra -Werror -g \
		-fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude \
		-DFORTIFY_PCI_HOST_TEST=1 tests/pci_test.cpp src/systems/pci/pci.cpp -o build/tests/pci
	@ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 build/tests/pci

test-vfs:
	@mkdir -p build/tests
	@$(HOST_CXX) -std=c++17 -Wall -Wextra -Werror -g \
		-fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude \
		tests/vfs_test.cpp src/systems/filesystem/vfs.cpp -o build/tests/vfs
	@ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 build/tests/vfs

test-process:
	@mkdir -p build/tests
	@$(HOST_CXX) -std=c++17 -Wall -Wextra -Werror -g \
		-fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude \
		tests/process_test.cpp src/systems/process/process.cpp -o build/tests/process
	@ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 build/tests/process

test-process-user-smoke: image
	@python3 tests/process_user_smoke_test.py "$(QEMU)" "$(ISO_OUT)"

test-renderer:
	@mkdir -p build/tests
	@$(HOST_CXX) -std=c++17 -Wall -Wextra -Werror -g \
		-fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude \
		tests/renderer_test.cpp src/systems/video/renderer.cpp -o build/tests/renderer
	@ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 build/tests/renderer

test-security:
	@mkdir -p build/tests
	@$(HOST_CXX) -std=c++17 -Wall -Wextra -Werror -g \
		-fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude \
		tests/security_status_test.cpp src/systems/security/security.cpp -o build/tests/security
	@ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 build/tests/security

test-cursor:
	@mkdir -p build/tests
	@$(HOST_CXX) -std=c++17 -Wall -Wextra -Werror -g \
		-fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude \
		-DFORTIFY_PCI_HOST_TEST=1 tests/cursor_test.cpp src/systems/pci/pci.cpp src/systems/video/cursor.cpp -o build/tests/cursor
	@ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 build/tests/cursor

test-boot-diagnostics:
	@mkdir -p build/tests
	@set -e; for diagnostic in 0 1; do \
		$(HOST_CXX) -std=c++17 -Wall -Wextra -Werror -g \
			-fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude \
			-DFORTIFY_BOOT_DIAGNOSTICS=$$diagnostic -DFORTIFY_SERIAL_HOST_TEST=1 \
			-DFORTIFY_DISPLAY_LOGS=1 -DFORTIFY_DISPLAY_INFO_LOGS=1 \
			tests/boot_diagnostics_test.cpp src/systems/serial/serial.cpp \
			src/systems/console/console.cpp src/systems/logging/log.cpp \
			-o build/tests/boot-diagnostics-$$diagnostic; \
		ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
			build/tests/boot-diagnostics-$$diagnostic; \
	done

run: image
	@command -v $(QEMU) >/dev/null 2>&1 || { echo "$(QEMU) is required to run the VM."; exit 1; }
	@if [ "$(QEMU_SHARE_ENABLE)" = "1" ] && [ ! -d "$(QEMU_SHARE_PATH)" ]; then \
		echo "QEMU_SHARE_ENABLE=1 requires an existing QEMU_SHARE_PATH directory: $(QEMU_SHARE_PATH)"; \
		exit 1; \
	fi
	@if [ -n "$(QEMU_SERIAL_INPUT)" ]; then \
		( sleep "$(QEMU_SERIAL_INPUT_DELAY)"; python3 -c 'import os,sys,time; data=sys.argv[1].replace("\\n","\n").replace("\\r","\r"); delay=float(sys.argv[2]); [(os.write(1, bytes([ord(ch)])), time.sleep(delay)) for ch in data]' "$(QEMU_SERIAL_INPUT)" "$(QEMU_SERIAL_CHAR_DELAY)" ) | $(QEMU) \
			-cdrom "$(ISO_OUT)" \
			-machine q35 \
			-cpu max \
			-m 1024 \
			-smp 8 \
			$(QEMU_NET_FLAGS) \
			$(QEMU_SHARE_FLAGS) \
			$(QEMU_DISPLAY_FLAGS) \
			$(QEMU_GPU_FLAGS) \
			$(QEMU_EXIT_DEVICE_FLAGS) \
			$(QEMU_EXTRA_FLAGS) \
			-serial stdio; \
	else \
		if [ -t 0 ]; then \
			old_tty="$$(stty -g)"; \
			stty -echo -icanon min 1 time 0; \
			trap 'stty "$$old_tty"' EXIT INT TERM; \
			$(QEMU) \
				-cdrom "$(ISO_OUT)" \
				-machine q35 \
				-cpu max \
				-m 1024 \
				-smp 8 \
				$(QEMU_NET_FLAGS) \
				$(QEMU_SHARE_FLAGS) \
				$(QEMU_DISPLAY_FLAGS) \
				$(QEMU_GPU_FLAGS) \
				$(QEMU_EXIT_DEVICE_FLAGS) \
				$(QEMU_EXTRA_FLAGS) \
				-serial stdio; \
			rc="$$?"; \
			stty "$$old_tty"; \
			trap - EXIT INT TERM; \
			exit "$$rc"; \
		else \
			$(QEMU) \
				-cdrom "$(ISO_OUT)" \
				-machine q35 \
				-cpu max \
				-m 1024 \
				-smp 8 \
				$(QEMU_NET_FLAGS) \
				$(QEMU_SHARE_FLAGS) \
				$(QEMU_DISPLAY_FLAGS) \
				$(QEMU_GPU_FLAGS) \
				$(QEMU_EXIT_DEVICE_FLAGS) \
				$(QEMU_EXTRA_FLAGS) \
				-serial stdio; \
		fi; \
	fi

run-share:
	@$(MAKE) QEMU_SHARE_ENABLE=1 SHARE_README_BRIDGE=1 QEMU_SHARE_PATH='$(CURDIR)' SHARE_README_FILE='$(CURDIR)/README.md' run

run-stress:
	@$(MAKE) BUILD_DIR=build-stress LINKER_SCRIPT=build/linker.ld AP_STRESS=1 LIMINE_BINARIES='$(SHARED_LIMINE_BINARIES)' run

clean:
	@rm -rf "$(OBJ_DIR)" "$(ISO_ROOT)" "$(KERNEL_OUT)" "$(ISO_OUT)" "$(LIMINE_BINARIES)"
	@rm -rf build-stress
