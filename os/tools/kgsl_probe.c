// kgsl_probe.c - read-only KGSL UAPI sanity check for the P705 port.
//
// Opens /dev/kgsl-3d0 and asks for KGSL_PROP_VERSION and KGSL_PROP_DEVICE_INFO.
// It does not allocate GPU memory or submit commands, so the GPU only performs
// the driver's normal first-open start.
//
// Build for the device (host cross toolchain):
//   arm-linux-musleabihf-gcc --sysroot=/opt/alpine-armv7 -O2 -static \
//       -o kgsl_probe os/tools/kgsl_probe.c
// Run on the device:
//   sudo ./kgsl_probe
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define KGSL_IOC_TYPE 0x09
#define KGSL_PROP_DEVICE_INFO 0x00000001
#define KGSL_PROP_VERSION 0x00000008

struct kgsl_device_getproperty {
    unsigned int type;
    void *value;
    unsigned int sizebytes;
};

struct kgsl_version {
    unsigned int drv_major;
    unsigned int drv_minor;
    unsigned int dev_major;
    unsigned int dev_minor;
};

struct kgsl_devinfo {
    unsigned int device_id;
    unsigned int chip_id;
    unsigned int mmu_enabled;
    unsigned int gmem_gpubaseaddr;
    unsigned int gpu_id;
    unsigned int gmem_sizebytes;
};

#define IOCTL_KGSL_DEVICE_GETPROPERTY \
    _IOWR(KGSL_IOC_TYPE, 0x2, struct kgsl_device_getproperty)

int main(void) {
    int fd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "open: %s\n", strerror(errno));
        return 1;
    }

    struct kgsl_device_getproperty p;
    struct kgsl_version v;
    memset(&v, 0, sizeof(v));
    p.type = KGSL_PROP_VERSION;
    p.value = &v;
    p.sizebytes = sizeof(v);
    if (ioctl(fd, IOCTL_KGSL_DEVICE_GETPROPERTY, &p) < 0) {
        fprintf(stderr, "GETPROPERTY VERSION: %s\n", strerror(errno));
        close(fd);
        return 2;
    }
    printf("kgsl version: drv=%u.%u dev=%u.%u\n",
           v.drv_major, v.drv_minor, v.dev_major, v.dev_minor);

    struct kgsl_devinfo di;
    memset(&di, 0, sizeof(di));
    p.type = KGSL_PROP_DEVICE_INFO;
    p.value = &di;
    p.sizebytes = sizeof(di);
    if (ioctl(fd, IOCTL_KGSL_DEVICE_GETPROPERTY, &p) < 0) {
        fprintf(stderr, "GETPROPERTY DEVICE_INFO: %s\n", strerror(errno));
        close(fd);
        return 3;
    }
    printf("devinfo: device_id=%u chip_id=0x%08x mmu=%u gpu_id=%u "
           "gmem_size=%u gpubase=0x%08x\n",
           di.device_id, di.chip_id, di.mmu_enabled, di.gpu_id,
           di.gmem_sizebytes, di.gmem_gpubaseaddr);

    close(fd);
    return 0;
}
