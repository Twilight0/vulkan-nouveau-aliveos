GLSLANG ?= glslangValidator
CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
# Mesa tree vendors the Vulkan headers.
VULKAN_INC ?= $(wildcard ../../src/mesa-26.3.2/include)
CFLAGS += $(if $(VULKAN_INC),-I$(VULKAN_INC))

all: vk-offscreen fullscreen.vert.spv fullscreen.frag.spv

vk-offscreen: main.c
	$(CC) $(CFLAGS) -o $@ $< -lvulkan

%.spv: %
	$(GLSLANG) -V $< -o $@

clean:
	rm -f vk-offscreen fullscreen.vert.spv fullscreen.frag.spv

.PHONY: all clean
