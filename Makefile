# Arcanist Player for PS4, built inside the arcanist-ps4-dev image by build.ps1 (after rust/build-ps4viz.sh made
# build/libps4viz.a). Makes build/pkg/ (the app as a folder: what shadPS4 runs) and build/<CONTENT_ID>.pkg (the fPKG to
# install on a console with GoldHEN).
TITLE       := Arcanist Player
APP_VERSION ?= 0.0.0-dev
PKG_VERSION := 01.00
TITLE_ID    := ARCP40001
CONTENT_ID  := IV0000-ARCP40001_00-ARCANISTPLAYER00

TC     := $(OO_PS4_TOOLCHAIN)
TOOLS  := $(TC)/bin/linux
B      := build
OBJDIR := $(B)/obj
PKGDIR := $(B)/pkg

# PRO'VIZ's GNM backend, from the linkfast-proviz repository (mounted at /deps/linkfast-proviz by build.ps1).
PROVIZ ?= /deps/linkfast-proviz
SRCS   := $(wildcard src/*.c) third_party/cjson/cJSON.c third_party/qrcodegen/qrcodegen.c
OBJS   := $(patsubst %.c,$(OBJDIR)/%.o,$(SRCS)) $(OBJDIR)/u4ex_gnm.o
CFLAGS := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -Wall -Wno-unused-function \
          -isysroot $(TC) -isystem $(TC)/include -iquote src -iquote $(B)/gen -iquote $(PROVIZ)/native/gnm -D'APP_VERSION="$(APP_VERSION)"' $(EXTRA_CFLAGS)
LIBS   := -lc -lkernel -lSceVideoOut -lSceGnmDriver -lSceAudioOut -lScePad -lSceUserService -lSceSysmodule \
          -lSceNet -lSceNetCtl -lSceImeDialog -lSceCommonDialog -lSceSystemService -lpthread
LDFLAGS := -m elf_x86_64 -pie --script $(TC)/link.x --eh-frame-hdr -L$(TC)/lib --gc-sections

all: $(B)/$(CONTENT_ID).pkg

$(OBJDIR)/%.o: %.c $(wildcard src/*.h)
	@mkdir -p $(dir $@)
	clang $(CFLAGS) -c -o $@ $<

$(OBJDIR)/u4ex_gnm.o: $(PROVIZ)/native/gnm/u4ex_gnm.c $(PROVIZ)/native/gnm/u4ex_gnm.h
	@mkdir -p $(OBJDIR)
	clang $(CFLAGS) -c -o $@ $<

$(OBJDIR)/src/gnm_host.o: $(B)/gen/gnm_programs.bin

$(B)/arcanist.elf: $(OBJS) $(B)/libps4viz.a
	ld.lld $(LDFLAGS) $(TC)/lib/crt1.o $(OBJS) $(B)/libps4viz.a $(LIBS) -o $@

$(PKGDIR)/eboot.bin: $(B)/arcanist.elf
	@mkdir -p $(PKGDIR)/sce_sys
	$(TOOLS)/create-fself -in=$< -out=$(B)/arcanist.oelf --eboot $@ --paid 0x3800000000000011

$(PKGDIR)/sce_sys/param.sfo: Makefile
	@mkdir -p $(PKGDIR)/sce_sys
	rm -f $@
	$(TOOLS)/PkgTool.Core sfo_new $@ >/dev/null
	$(TOOLS)/PkgTool.Core sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1 >/dev/null
	$(TOOLS)/PkgTool.Core sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value '$(PKG_VERSION)' >/dev/null
	$(TOOLS)/PkgTool.Core sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 0 >/dev/null
	$(TOOLS)/PkgTool.Core sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value 'gd' >/dev/null
	$(TOOLS)/PkgTool.Core sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)' >/dev/null
	$(TOOLS)/PkgTool.Core sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0 >/dev/null
	$(TOOLS)/PkgTool.Core sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0 >/dev/null
	$(TOOLS)/PkgTool.Core sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value '$(TITLE)' >/dev/null
	$(TOOLS)/PkgTool.Core sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)' >/dev/null
	$(TOOLS)/PkgTool.Core sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value '$(PKG_VERSION)' >/dev/null

$(PKGDIR)/sce_sys/icon0.png: sce_sys/icon0.png
	@mkdir -p $(PKGDIR)/sce_sys
	cp $< $@

# The system's loader wants libc.prx and libSceFios2.prx in /app0/sce_module (firmware 11.00 stops the app with
# PRX_SCE_MODULE_LOAD_ERROR before main without them, as it does for every PS4 app), and the "about" notice. They are the
# OpenOrbis toolchain's own homebrew modules (fingerprint OPENORBIS-HOMEBREW), copied from its samples when building,
# never committed here.
SAMPLE := $(TC)/samples/hello_world
$(PKGDIR)/sce_module/%.prx: $(SAMPLE)/sce_module/%.prx
	@mkdir -p $(dir $@)
	cp $< $@
$(PKGDIR)/sce_sys/about/right.sprx: $(SAMPLE)/sce_sys/about/right.sprx
	@mkdir -p $(dir $@)
	cp $< $@

PKGFILES := eboot.bin sce_sys/param.sfo sce_sys/icon0.png sce_sys/about/right.sprx sce_module/libc.prx sce_module/libSceFios2.prx

$(B)/$(CONTENT_ID).pkg: $(addprefix $(PKGDIR)/,$(PKGFILES))
	cd $(PKGDIR) && $(TOOLS)/create-gp4 -out pkg.gp4 --content-id=$(CONTENT_ID) --files "$(PKGFILES)" >/dev/null
	cd $(PKGDIR) && $(TOOLS)/PkgTool.Core pkg_build pkg.gp4 ../ >/dev/null
	@ls -la $@

clean:
	rm -rf $(OBJDIR) $(PKGDIR) $(B)/arcanist.* $(B)/*.pkg

.PHONY: all clean
