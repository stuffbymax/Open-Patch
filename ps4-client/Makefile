# Open Patch for PS4: build with the OpenOrbis toolchain.
#   export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
#   export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1      # PkgTool.Core needs this when ICU is not installed
#   make            # produces the .pkg
# Requirements: clang/clang++ 18+, ld.lld, and (for PkgTool.Core on Linux) libssl 1.1 on LD_LIBRARY_PATH.

TITLE       := Open Patch
VERSION     := 1.00
TITLE_ID    := OPAT00001
CONTENT_ID  := IV0000-OPAT00001_00-OPENPATCH0000001

LIBS        := -lc -lkernel -lc++ -lSceVideoOut -lSceSysmodule -lSceFreeType -lSceNet -lSceSsl -lSceHttp \
               -lScePad -lSceUserService -lSceSystemService -lSceBgft
EXTRAFLAGS  := -DGRAPHICS_USES_FONT -DOP_PS4 -D_GNU_SOURCE -Isrc -O2
ASSETS      := $(wildcard assets/fonts/*)
LIBMODULES  := $(wildcard sce_module/*)

TOOLCHAIN   := $(OO_PS4_TOOLCHAIN)
INTDIR      := build/x64

SRCS := $(filter-out src/ui/stb_image.h, $(wildcard src/core/*.cpp src/downloads/*.cpp src/repositories/*.cpp src/metadata/*.cpp \
        src/settings/*.cpp src/ui/*.cpp src/platform/ps4/*.cpp src/main.cpp))
OBJS := $(patsubst src/%.cpp,$(INTDIR)/%.o,$(SRCS))

CFLAGS      := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -c $(EXTRAFLAGS) -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include
CXXFLAGS    := $(CFLAGS) -std=c++17 -isystem $(TOOLCHAIN)/include/c++/v1
LDFLAGS     := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr -L$(TOOLCHAIN)/lib $(LIBS) $(TOOLCHAIN)/lib/crt1.o

UNAME_S     := $(shell uname -s)
ifeq ($(UNAME_S),Linux)
  CCX  := clang++
  LD   := ld.lld
  CDIR := linux
endif
ifeq ($(UNAME_S),Darwin)
  CCX  := /usr/local/opt/llvm/bin/clang++
  LD   := /usr/local/opt/llvm/bin/ld.lld
  CDIR := macos
endif
TOOL := $(TOOLCHAIN)/bin/$(CDIR)

all: $(CONTENT_ID).pkg

$(CONTENT_ID).pkg: pkg.gp4
	$(TOOL)/PkgTool.Core pkg_build $< .

pkg.gp4: eboot.bin sce_sys/about/right.sprx sce_sys/param.sfo sce_sys/icon0.png $(LIBMODULES) $(ASSETS)
	$(TOOL)/create-gp4 -out $@ --content-id=$(CONTENT_ID) --files "$^"

sce_sys/param.sfo: Makefile
	$(TOOL)/PkgTool.Core sfo_new $@
	$(TOOL)/PkgTool.Core sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	$(TOOL)/PkgTool.Core sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value '$(VERSION)'
	$(TOOL)/PkgTool.Core sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 0
	$(TOOL)/PkgTool.Core sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value 'gd'
	$(TOOL)/PkgTool.Core sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)'
	$(TOOL)/PkgTool.Core sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	$(TOOL)/PkgTool.Core sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	$(TOOL)/PkgTool.Core sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value '$(TITLE)'
	$(TOOL)/PkgTool.Core sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)'
	$(TOOL)/PkgTool.Core sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value '$(VERSION)'

eboot.bin: $(OBJS)
	$(LD) $(OBJS) -o $(INTDIR)/openpatch.elf $(LDFLAGS)
	$(TOOL)/create-fself -in=$(INTDIR)/openpatch.elf -out=$(INTDIR)/openpatch.oelf --eboot "eboot.bin" --paid 0x3800000000000011

$(INTDIR)/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CCX) $(CXXFLAGS) -o $@ $<

clean:
	rm -rf build eboot.bin pkg.gp4 sce_sys/param.sfo $(CONTENT_ID).pkg

.PHONY: all clean
