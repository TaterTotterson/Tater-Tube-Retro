XBE_TITLE = Tater\ Tube\ Retro
NXDK_SDL = y
NXDK_NET = y
XVID_ROOT = /tmp/xvidcore
NXAUDIO_ROOT = /tmp/tater-dsp
SDL_SOURCE = $(NXDK_DIR)/lib/sdl/SDL2/src
include $(XVID_ROOT)/build/generic/sources.inc
XVID_SRCS = $(addprefix $(XVID_ROOT)/src/,$(SRC_GENERIC))
NXAUDIO_SRCS = $(addprefix $(NXAUDIO_ROOT)/,audio_core.c audio_buffer.c audio_voice.c)
XBOX_AUDIO_ADAPTER = $(CURDIR)/audio/SDL_xboxaudio.c
SRCS = $(wildcard $(CURDIR)/*.c) $(XVID_SRCS) $(XBOX_AUDIO_ADAPTER) $(NXAUDIO_SRCS)
SHADER_OBJS = video-vertex.inl video-fragment.inl
# Leave room for the FTP listener, each client's control and data sockets,
# and Retro's HTTP/media connections. The build script rebuilds lwIP with these flags.
NXDK_CFLAGS = -std=c11 -O2 -Wall -Wextra -DMEMP_NUM_NETCONN=16 -DSO_REUSE=1
NXDK_CFLAGS += -I/tmp/bearssl/inc -I/tmp/jitterentropy -I$(CURDIR)/crypto -DJENT_STATIC_LIB
NXDK_CFLAGS += -I$(XVID_ROOT)/src

include $(NXDK_DIR)/Makefile

$(NXDK_DIR)/lib/sdl/SDL2_image/IMG_jpg.obj: private NXDK_CFLAGS += -DFAST_JPEG
$(XVID_SRCS:.c=.obj): private NXDK_CFLAGS += -O3 -DWIN32 -DARCH_IS_GENERIC -DARCH_IS_32BIT
# This app provides SDL's Xbox audio bootstrap. The SDK library can still
# supply its original backend to separate executables in the same build.
$(XBOX_AUDIO_ADAPTER:.c=.obj): private NXDK_CFLAGS += -I$(SDL_SOURCE) -I$(SDL_SOURCE)/audio -I$(NXAUDIO_ROOT)/include
$(NXAUDIO_SRCS:.c=.obj): private NXDK_CFLAGS += -I$(NXAUDIO_ROOT)/include
$(NXAUDIO_ROOT)/audio_core.obj: $(NXAUDIO_ROOT)/passthrough.out

main.exe: $(CURDIR)/crypto/bearssl.lib $(CURDIR)/crypto/jitterentropy.lib
