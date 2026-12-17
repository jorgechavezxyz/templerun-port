TARGET = runner
OBJS = main.o pathdata.o deathdata.o objdata.o ../engine/core.o ../engine/gfx.o ../engine/res.o ../engine/audio.o ../engine/skin.o ../engine/ui.o ../engine/fx.o

CFLAGS = -O2 -G0 -Wall -g -I../engine
ifeq ($(RELEASE),1)
CFLAGS += -DTEST_HOOKS=0   # release: no test hooks (each one probes the Memory Stick for a trigger file, ~10 ms a probe)
endif
LIBS = -lpspdebug -lpspgum_vfpu -lpspvfpu -lpspgu -lpspaudiolib -lpspaudio -lpsprtc -lpsppower -lpspmp3 -lpsputility -lz -lm

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Temple Run
PSP_EBOOT_ICON = ICON0.PNG
PSP_EBOOT_PIC1 = PIC1.PNG

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
