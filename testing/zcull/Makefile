# ZCULL probes for NVK on pre-GSP parts.
#
#   make            build the probes and the no_zcull.so shim
#   bash run.sh correctness [seeds]   stencil x depth x ZCULL, on versus off
#   bash run.sh wide                  ZCULL on 16369..16384 pixel wide images
#   bash run.sh perf [rounds]         ZCULL on versus off, and two libraries
#
# MESA_INC points at a Mesa source tree for the Vulkan headers, as in ../.
CC ?= gcc
MESA_INC := $(wildcard ../../src/mesa-*/include)
DRM_CFLAGS := $(shell pkg-config --cflags libdrm 2>/dev/null)
CFLAGS ?= -O2 -Wall -Wextra -Werror -Wno-unused-parameter \
          $(addprefix -I,$(MESA_INC))
LDFLAGS ?= -lvulkan

SHADERS = szc.vert szc-flat.frag szc-depth-any.frag szc-depth-less.frag \
          szc-depth-greater.frag szc-discard.frag
SPV = szc-vert.spv szc-flat.spv szc-depth-any.spv szc-depth-less.spv \
      szc-depth-greater.spv szc-discard.spv

all: vk_stencil_zcull vk_s8copy vk_zwide vk_gamefill no_zcull.so

GLSL = glslangValidator -V --target-env vulkan1.0
szc-vert.spv: szc.vert ; $(GLSL) -o $@ $<
szc-flat.spv: szc-flat.frag ; $(GLSL) -o $@ $<
szc-depth-any.spv: szc-depth-any.frag ; $(GLSL) -o $@ $<
szc-depth-less.spv: szc-depth-less.frag ; $(GLSL) -o $@ $<
szc-depth-greater.spv: szc-depth-greater.frag ; $(GLSL) -o $@ $<
szc-discard.spv: szc-discard.frag ; $(GLSL) -o $@ $<

# Generated, not checked in: the SPIR-V blobs differ with the glslang version.
szc-spv.h: mkspv.py $(SPV)
	python3 mkspv.py

vk_stencil_zcull: vk_stencil_zcull.c szc-spv.h
	$(CC) $(CFLAGS) -I. -o $@ $< $(LDFLAGS) -lm

vk_s8copy: vk_s8copy.c
	$(CC) $(CFLAGS) -I. -o $@ $< $(LDFLAGS)

vk_zwide: vk_zwide.c szc-spv.h
	$(CC) $(CFLAGS) -I. -o $@ $< $(LDFLAGS)

no_zcull.so: no_zcull.c
	$(CC) -O2 -shared -fPIC $(DRM_CFLAGS) -o $@ $< -ldl

GF_SHADERS = vk-gamefill.vert vk-gamefill-frag-big.frag \
             vk-gamefill-frag-small.frag vk-gamefill-frag-tex.frag \
             vk-gamefill-frag-pressure.frag
GF_SPV = vk-gamefill.vert.spv vk-gamefill-frag-big.spv \
         vk-gamefill-frag-small.spv vk-gamefill-frag-tex.spv \
         vk-gamefill-frag-pressure.spv

vk-gamefill.vert.spv: vk-gamefill.vert ; $(GLSL) -o $@ $<
vk-gamefill-frag-big.spv: vk-gamefill-frag-big.frag ; $(GLSL) -o $@ $<
vk-gamefill-frag-small.spv: vk-gamefill-frag-small.frag ; $(GLSL) -o $@ $<
vk-gamefill-frag-tex.spv: vk-gamefill-frag-tex.frag ; $(GLSL) -o $@ $<
vk-gamefill-frag-pressure.spv: vk-gamefill-frag-pressure.frag ; $(GLSL) -o $@ $<

vk-gamefill-spv.h: mkspv-gamefill.py $(GF_SPV)
	python3 mkspv-gamefill.py

vk_gamefill: vk_gamefill.c vk-gamefill-spv.h
	$(CC) $(CFLAGS) -I. -o $@ $< $(LDFLAGS) -lm

clean:
	rm -f vk_stencil_zcull vk_s8copy vk_zwide vk_gamefill no_zcull.so $(SPV) szc-spv.h $(GF_SPV) vk-gamefill-spv.h

.PHONY: all clean
