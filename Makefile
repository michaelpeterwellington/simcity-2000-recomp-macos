# SimCity 2000 (Win95 Special Edition) recompiled for Apple Silicon.
# make lift   translate game/SIMCITY.EXE to C in build/gen
# make -j12   build build/sc2k
PC   := upstream/pcrecomp/runtime
HLE  := $(PC)/win32hle
BASE := -DRECOMP_MEM_BASE=0x100000000000ull -DRECOMP_RETADDR=0u
SDL  := -I/opt/homebrew/include -I/opt/homebrew/opt/freetype/include/freetype2
LIBS := -L/opt/homebrew/lib -lSDL3 -L/opt/homebrew/opt/freetype/lib -lfreetype -framework CoreFoundation -framework AppKit -framework AudioToolbox -framework UniformTypeIdentifiers -lm
INC  := -Isrc -I$(PC)/recomp32 -I$(HLE) -Ibuild/gen
GEN  := $(patsubst build/gen/%.c,build/obj/gen/%.o,$(wildcard build/gen/recomp_*.c))
# the toolchain modules used as they are
HSRC := $(addprefix $(HLE)/,guest_mem.c host_lite.c pe_loader.c hle_path.c module.c kernel32.c kernel32_ext.c kernel32_crt.c eh32.c advapi32.c winmm.c)
# a file in src/ with the same name replaces the toolchain's
OURS := $(notdir $(wildcard src/*.c))
HOBJ := $(patsubst %.c,build/obj/hle/%.o,$(filter-out $(OURS),$(notdir $(HSRC))))
SOBJ := $(patsubst %.c,build/obj/src/%.o,$(OURS)) $(patsubst src/%.m,build/obj/src/%.o,$(wildcard src/*.m))

build/sc2k: $(GEN) $(HOBJ) $(SOBJ)
	cc -g -o $@ $^ $(LIBS)
gen: $(GEN)
build/obj/gen/%.o: build/gen/%.c build/gen/recomp_funcs.h
	@mkdir -p $(@D); cc -O1 -w -gline-tables-only -fno-strict-aliasing -fwrapv $(BASE) $(INC) -c $< -o $@
build/obj/hle/%.o: $(HLE)/%.c
	@mkdir -p $(@D); cc -O2 -g -w -fno-strict-aliasing $(BASE) $(SDL) $(INC) -c $< -o $@
build/obj/src/%.o: src/%.c $(wildcard src/*.h)
	@mkdir -p $(@D); cc -O2 -g -Wall -Wno-unused-function -Wno-parentheses -Wno-misleading-indentation -fno-strict-aliasing $(BASE) $(SDL) $(INC) -c $< -o $@
build/obj/src/%.o: src/%.m
	@mkdir -p $(@D); cc -O2 -g -fobjc-arc -Wall $(BASE) $(SDL) $(INC) -c $< -o $@
# the entry thunks src/fixes.c replaces
FIXED := 00402388 00401DCA 00401753 00402743 00401F50 00401DED
lift:
	@mkdir -p upstream/simcity2000/analysis
	.venv/bin/python patch.py game/SIMCITY.EXE build/SIMCITY.EXE build/d32_funcs.json build/patched_funcs.json
	PCRECOMP="$(CURDIR)/upstream/pcrecomp" .venv/bin/python upstream/simcity2000/run_lift.py --exe "$(CURDIR)/build/SIMCITY.EXE" --catalog "$(CURDIR)/build/patched_funcs.json" --out "$(CURDIR)/build/gen"
	for f in $(FIXED); do sed -i '' "s/^void sub_$$f(void);/__attribute__((weak)) &/" build/gen/recomp_funcs.h; done
.PHONY: gen lift
