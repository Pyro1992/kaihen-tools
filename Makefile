#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------


ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
# devkitPro's rules: Switch 1 with make, Switch 2 with make SWITCH2=1
include ${TOPDIR}/lib/libultrahand/ultrahand_rules.mk


#---------------------------------------------------------------------------------
# TARGET is the name of the output
# BUILD is the directory where object files & intermediate files will be placed
# SOURCES is a list of directories containing source code
# DATA is a list of directories containing data files
# INCLUDES is a list of directories containing header files
# ROMFS is the directory containing data to be added to RomFS, relative to the Makefile (Optional)
#
# NO_ICON: if set to anything, do not use icon.
# NO_NACP: if set to anything, no .nacp file is generated.
# APP_TITLE is the name of the app stored in the .nacp file (Optional)
# APP_AUTHOR is the author of the app stored in the .nacp file (Optional)
# APP_VERSION is the version of the app stored in the .nacp file (Optional)
# APP_TITLEID is the titleID of the app stored in the .nacp file (Optional)
# ICON is the filename of the icon (.jpg), relative to the project folder.
#   If not set, it attempts to use one of the following (in this order):
#	 - <Project name>.jpg
#	 - icon.jpg
#	 - <libnx folder>/default_icon.jpg
#
# CONFIG_JSON is the filename of the NPDM config file (.json), relative to the project folder.
#   If not set, it attempts to use one of the following (in this order):
#	 - <Project name>.json
#	 - config.json
#   If a JSON file is provided or autodetected, an ExeFS PFS0 (.nsp) is built instead
#   of a homebrew executable (.nro). This is intended to be used for sysmodules.
#   NACP building is skipped as well. #lib/Atmosphere-libs/libexosphere/source/pmic
#---------------------------------------------------------------------------------
APP_TITLE	:= kaiHEN Tools
APP_AUTHOR	:= Pyro1992
APP_VERSION	:= 0.2.0
TARGET		:= kaihen-tools
BUILD		:= build
SOURCES		:= source common
INCLUDES	:= source common include
NO_ICON		:= 1

# This location should reflect where you place the libultrahand directory (lib can vary between projects).
include ${TOPDIR}/lib/libultrahand/ultrahand.mk


#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH := -march=armv8-a+simd+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS := -g -Wall -O2 -ffunction-sections -fdata-sections -flto \
          -fuse-linker-plugin -fomit-frame-pointer -finline-small-functions \
          -fno-strict-aliasing -frename-registers -falign-functions=16 \
          $(ARCH) $(DEFINES)

CFLAGS += $(INCLUDE) -D__SWITCH__ -DAPP_VERSION="\"$(APP_VERSION)\"" -D_FORTIFY_SOURCE=2


#---------------------------------------------------------------------------------
# options for libultrahand
#---------------------------------------------------------------------------------

# Overlay UI config path
UI_OVERRIDE_PATH := /config/kaihen-tools/
CFLAGS += -DUI_OVERRIDE_PATH="\"$(UI_OVERRIDE_PATH)\""

# Enable Widget
CFLAGS += -DUSING_WIDGET_DIRECTIVE=1

# Status Monitor mode: a mode in tsl::lastMode stays shown on HOME, power and the combo
CFLAGS += -DIS_STATUS_MONITOR_DIRECTIVE=1

# Downloads nothing: no curl/mbedtls (Switch 2)
ifeq ($(SWITCH2),1)
CFLAGS += -DULTRAHAND_NO_CURL=1
endif

# Exception wrap utilization (for smaller compilation size)
CFLAGS += -DUSE_EXCEPTION_WRAP=1

# Requires USE_EXCEPTION_WRAP and inclusion of exception_wrap.hpp in main
LDFLAGS += -Wl,-wrap,__cxa_throw \
           -Wl,-wrap,_Unwind_Resume \
           -Wl,-wrap,__gxx_personality_v0


#---------------------------------------------------------------------------------


CXXFLAGS := $(CFLAGS) -std=c++23 -Wno-dangling-else -ffast-math -fno-unwind-tables -fno-asynchronous-unwind-tables 

ASFLAGS := $(ARCH)
LDFLAGS += -specs=$(DEVKITPRO)/libnx/switch.specs $(ARCH) -Wl,-Map,$(notdir $*.map)

# Essential libraries for Ultrahand Overlay
LIBS := -lnx

CXXFLAGS += -fno-exceptions -ffunction-sections -fdata-sections -fno-rtti
LDFLAGS += -Wl,--as-needed -Wl,--gc-sections



# For Ensuring Parallel LTRANS Jobs w/ GCC, make -j N (for convenience)
# ------------------------------------------------------------
# Detect how many logical CPUs are available, cross-platform
# ------------------------------------------------------------
NPROC := $(shell \
	getconf _NPROCESSORS_ONLN 2>/dev/null || \
	nproc 2>/dev/null || \
	sysctl -n hw.ncpu 2>/dev/null || \
	echo 1)

# Fallback if detection somehow failed
ifeq ($(strip $(NPROC)),)
	NPROC := 1
endif

# ------------------------------------------------------------
# Set parallelism flags only if user didn't pass -j manually
# ------------------------------------------------------------
ifeq (,$(filter -j -j%,$(MAKEFLAGS)))
	MAKEFLAGS += -j$(NPROC)
endif

# ------------------------------------------------------------
# Enable link-time optimization with parallel jobs
# ------------------------------------------------------------
CXXFLAGS += -flto=$(NPROC)
LDFLAGS  += -flto=$(NPROC)


# Add -z notext to LDFLAGS to allow dynamic relocations in read-only segments
#LDFLAGS += -z notext

# For Ensuring Parallel LTRANS Jobs w/ Clang, make -j6
#CXXFLAGS += -flto -flto-jobs=6
#LDFLAGS += -flto-jobs=6

# Switch 2 settings (make SWITCH2=1); nothing changes for Switch 1
include ${TOPDIR}/lib/libultrahand/ultrahand_switch2.mk

#---------------------------------------------------------------------------------
# list of directories containing libraries, this must be the top level containing
# include and lib
#---------------------------------------------------------------------------------
LIBDIRS := $(PORTLIBS) $(LIBNX)

include ${TOPDIR}/lib/libultrahand/ultrahand_overlay.mk
