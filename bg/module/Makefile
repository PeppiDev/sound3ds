# Sound3DS BG: módulo de sistema (ELF). El .cxi lo arma scripts/build_bg.sh con makerom.
ifeq ($(strip $(DEVKITARM)),)
$(error "Falta DEVKITARM")
endif
include $(DEVKITARM)/3ds_rules

TARGET  := s3dsbg
ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS  := -g -Wall -O2 -mword-relocations -ffunction-sections $(ARCH) \
           -I$(CTRULIB)/include -D__3DS__ -DARM11
LDFLAGS := -specs=3dsx.specs -g $(ARCH) -Wl,-Map,build/$(TARGET).map
LIBS    := -L$(CTRULIB)/lib -lctru -lm

OFILES  := $(patsubst source/%.c,build/%.o,$(wildcard source/*.c))

all: $(TARGET).elf

build/%.o: source/%.c
	@mkdir -p build
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(OFILES)
	$(CC) $(LDFLAGS) $(OFILES) $(LIBS) -o $@

clean:
	@rm -rf build $(TARGET).elf
