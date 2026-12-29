CC ?= gcc
MINGW_CC ?= x86_64-w64-mingw32-gcc
MESA_INC := $(wildcard ../src/mesa-*/include)
# -Wno-unused-*: vk_smoke.c carries a few dead helpers/SPIR-V blobs that
# predate this file's last cleanup; they are harmless but break -Werror.
CFLAGS ?= -O2 -Wall -Wextra -Werror \
          -Wno-unused-function -Wno-unused-const-variable \
          $(addprefix -I,$(MESA_INC))
LDFLAGS ?= -lvulkan

SPV_HEADERS = \
	shaders/tri.vert.spv.h \
	shaders/tri.frag.spv.h \
	shaders/tex.frag.spv.h \
	shaders/comp_ssbo.comp.spv.h \
	shaders/comp_tex_dyn.comp.spv.h \
	shaders/comp_img_store.comp.spv.h \
	shaders/comp_img_rw.comp.spv.h \
	shaders/indexed_ubo.vert.spv.h \
	shaders/indexed_ubo.frag.spv.h \
	shaders/frag_depth.vert.spv.h \
	shaders/frag_depth.frag.spv.h \
	shaders/instanced_div.vert.spv.h \
	shaders/instanced_div.frag.spv.h \
	shaders/sampler_lod.vert.spv.h \
	shaders/sampler_lod.frag.spv.h \
	shaders/comp_fp16_fetch.comp.spv.h \
	shaders/comp_fp16_fetch_wide.comp.spv.h \
	shaders/comp_fp16_fetch_fixed.comp.spv.h \
	shaders/comp_globalid.comp.spv.h \
	shaders/comp_fp16_ssbo.comp.spv.h

all: vk_smoke bench_compute_dispatch

shaders/%.vert.spv.h: shaders/%.vert
	glslangValidator -V --vn $*_vert_spv -o $@ $<

shaders/%.frag.spv.h: shaders/%.frag
	glslangValidator -V --vn $*_frag_spv -o $@ $<

shaders/%.comp.spv.h: shaders/%.comp
	glslangValidator -V --vn $*_comp_spv -o $@ $<

vk_smoke: vk_smoke.c $(SPV_HEADERS)
	$(CC) $(CFLAGS) -I. -o $@ $< $(LDFLAGS)

bench_compute_dispatch: bench_compute_dispatch.c shaders/comp_mul2.comp.spv.h
	$(CC) $(CFLAGS) -I. -pthread -o $@ $< $(LDFLAGS)

d3d11_smoke.exe: d3d11_smoke.c
	$(MINGW_CC) -O2 -Wall $< -o $@ -ld3d11 -ldxgi -luuid

clean:
	rm -f vk_smoke d3d11_smoke.exe shaders/*.spv.h

# Run against the in-tree build (NOT the system-installed driver, which may be stale)
NVK_ICD ?= $(abspath ../src/mesa-26.3.1/build-nvk/src/nouveau/vulkan/nouveau_devenv_icd.x86_64.json)
check: vk_smoke
	VK_DRIVER_FILES=$(NVK_ICD) ./vk_smoke

.PHONY: all clean check
