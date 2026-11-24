.DEFAULT_GOAL := help

PROJECT_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))

include $(PROJECT_DIR)/script/uboot.mk

.PHONY: help
help:
	@echo "make uboot             Build and collect u-boot.imx"
	@echo "make uboot-saveconfig  Save the current build configuration"
	@echo "make uboot-info        Show paths and compiler"
