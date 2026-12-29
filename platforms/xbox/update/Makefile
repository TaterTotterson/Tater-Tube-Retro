XBE_TITLE = Tater\ Tube\ Retro\ Updater
SRCS = $(CURDIR)/installer.c $(CURDIR)/../replace.c $(CURDIR)/../ota_payload.c
NXDK_CFLAGS = -std=c11 -O2 -Wall -Wextra -I/tmp/bearssl/inc

include $(NXDK_DIR)/Makefile

main.exe: $(CURDIR)/../crypto/bearssl.lib
