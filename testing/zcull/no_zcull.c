/* LD_PRELOAD shim for an A/B on a single boot: make only the ZCULL info
 * ioctl fail, so mesa sets has_zcull_info = false and NVK runs without
 * ZCULL on the module that is already loaded.
 *
 *   gcc -O2 -shared -fPIC -o no_zcull.so no_zcull.c
 *   LD_PRELOAD=$PWD/no_zcull.so ./vk_zwide 16384
 *
 * Check it is active by running the stencil probe with it: with the shim
 * loaded NVK allocates no ZCULL plane, so its plain and ZC_XFER runs agree.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <sys/ioctl.h>

#include <drm/drm.h>
#include <drm/nouveau_drm.h>

int
ioctl(int fd, unsigned long request, ...)
{
	static int (*real_ioctl)(int, unsigned long, ...);
	void *arg;
	va_list ap;

	if (!real_ioctl)
		real_ioctl = dlsym(RTLD_NEXT, "ioctl");

	va_start(ap, request);
	arg = va_arg(ap, void *);
	va_end(ap);

	if (request == DRM_IOCTL_NOUVEAU_GET_ZCULL_INFO) {
		errno = ENOTTY;
		return -1;
	}

	return real_ioctl(fd, request, arg);
}
