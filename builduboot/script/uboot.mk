UBOOT_SRC ?= $(HOME)/imx6ull/imx6ull/uboot-imx
UBOOT_OUT ?= $(HOME)/imx6ull/build-uboot-emmc-test

UBOOT_CONFIG := $(PROJECT_DIR)/configs/uboot.config
UBOOT_IMAGE_DIR := $(PROJECT_DIR)/output

UBOOT_CROSS_COMPILE ?= $(HOME)/toolchains/arm-gnu-toolchain-11.3.rel1-x86_64-arm-none-linux-gnueabihf/bin/arm-none-linux-gnueabihf-
UBOOT_JOBS ?= 4

export PATH := /usr/bin:/bin:$(PATH)

.PHONY: uboot uboot-check uboot-config uboot-build uboot-install
.PHONY: uboot-saveconfig uboot-info

uboot: uboot-install

uboot-check:
	@test -f "$(UBOOT_SRC)/Makefile" || { echo "U-Boot source not found"; exit 1; }
	@test -f "$(UBOOT_CONFIG)" || { echo "Saved configuration not found"; exit 1; }
	@test -x "$(UBOOT_CROSS_COMPILE)gcc" || { echo "ARM compiler not found"; exit 1; }
	@case "$$("$(UBOOT_CROSS_COMPILE)gcc" -dumpmachine)" in \
		arm*-linux-gnueabi*) ;; \
		*) echo "Incorrect compiler target"; exit 1 ;; \
	esac

uboot-config: uboot-check
	mkdir -p "$(UBOOT_OUT)"
	cp "$(UBOOT_CONFIG)" "$(UBOOT_OUT)/.config"
	+$(MAKE) -C "$(UBOOT_SRC)" \
		ARCH=arm CROSS_COMPILE="$(UBOOT_CROSS_COMPILE)" \
		O="$(UBOOT_OUT)" olddefconfig

uboot-build: uboot-config
	+$(MAKE) -C "$(UBOOT_SRC)" \
		ARCH=arm CROSS_COMPILE="$(UBOOT_CROSS_COMPILE)" \
		O="$(UBOOT_OUT)" -j$(UBOOT_JOBS) u-boot.imx

uboot-install: uboot-build
	mkdir -p "$(UBOOT_IMAGE_DIR)"
	cp "$(UBOOT_OUT)/u-boot.imx" "$(UBOOT_IMAGE_DIR)/u-boot.imx"
	@echo "Completed: $(UBOOT_IMAGE_DIR)/u-boot.imx"

uboot-saveconfig:
	@test -f "$(UBOOT_OUT)/.config" || { echo "Build configuration not found"; exit 1; }
	mkdir -p "$(PROJECT_DIR)/configs"
	cp "$(UBOOT_OUT)/.config" "$(UBOOT_CONFIG)"
	@echo "Saved: $(UBOOT_CONFIG)"

uboot-info:
	@echo "Source:   $(UBOOT_SRC)"
	@echo "Build:    $(UBOOT_OUT)"
	@echo "Config:   $(UBOOT_CONFIG)"
	@echo "Image:    $(UBOOT_IMAGE_DIR)/u-boot.imx"
	@"$(UBOOT_CROSS_COMPILE)gcc" -dumpmachine
