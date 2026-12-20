.DEFAULT_GOAL := build

PROJECT_ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
ANDROID_SDK_ROOT ?= $(if $(ANDROID_HOME),$(ANDROID_HOME),$(HOME)/android-sdk)
NDK_PATH ?= $(if $(ANDROID_NDK_HOME),$(ANDROID_NDK_HOME),$(lastword $(sort $(wildcard $(ANDROID_SDK_ROOT)/ndk/*))))
OUT_DIR := $(PROJECT_ROOT)/build/proot-distro-nolib/arm64
PYTHON ?= python3
JOBS ?= 2

ifeq ($(origin CC),default)
CC := clang
endif
ifeq ($(origin AR),default)
AR := llvm-ar
endif

export NDK_PATH CC AR JOBS OUT_DIR

.PHONY: build package test clean help

build:
	@sh "$(PROJECT_ROOT)/scripts/build-proot-nolib.sh"

package: build
	@sh "$(PROJECT_ROOT)/scripts/package-proot-nolib.sh"

test: build
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_proot_nolib.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_chdn.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_catalog.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_cache.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_recovery.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_install.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_custom.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_oci.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_resume.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_archive.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_streams.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_config.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_events.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_system_errors.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_startup.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_exec_policy.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_instances.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_instance_operations.py" -v
	@PROOT_NOLIB_BINARY="$(OUT_DIR)/proot-distro-nolib" $(PYTHON) "$(PROJECT_ROOT)/tests/test_pdn_dev_full.py" -v

clean:
	rm -rf "$(PROJECT_ROOT)/build/proot-distro-nolib"

help:
	@printf '%s\n' 'make                 Build the ARM64 Android pdn and engine' 'make test            Build and run Android regression tests' 'make package         Build and package binaries, licenses and source' 'make clean           Remove this engine build only' 'make NDK_PATH=...    Select an Android NDK installation' 'Output: $(OUT_DIR)/pdn and proot-distro-nolib'
