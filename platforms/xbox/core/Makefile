XBE_TITLE = Tater\ Tube\ SNES
NXDK_SDL = y
LOAD_FROM_MEMORY = 1
LIBRETRO_DIR := $(CURDIR)/snes9x2005
CORE_DIR := $(LIBRETRO_DIR)/source
include $(LIBRETRO_DIR)/Makefile.common
SRCS = $(CURDIR)/player.c $(SOURCES_C)
NXDK_CFLAGS = -O2 -std=gnu11 -D_MAX_PATH=260 -include time.h -I$(CURDIR)/compat -D__LIBRETRO__ -include xboxkrnl/xboxkrnl.h $(FLAGS) -I$(NXDK_DIR)/lib/zlib/zlib
include $(NXDK_DIR)/Makefile
