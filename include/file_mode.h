#ifndef FILE_MODE_H
#define FILE_MODE_H

#include <stdint.h>

/*
 * Directory flags keep their old size. Untagged entries, including boot
 * programs in earlier SimpleFS images, belong to root with mode 0755.
 */
#define FILE_UID_MAX 65535u
/* Bits 25..30 were zero on old disks. GID 0 means no group. */
#define FILE_GID_MAX 63u
#define FILE_MODE_TAG 0x80000000u

/* Only the primary GID is written into a new directory entry. Supplementary
 * memberships are transient and use one bit per GID. Bit zero is unused. */
struct file_identity {
    uint32_t uid;
    uint32_t gid;
    uint64_t supplementary;
};

static inline uint32_t FILE_UID(uint32_t flags) {
    return (flags & FILE_MODE_TAG) ? (flags >> 9) & FILE_UID_MAX : 0;
}

static inline uint32_t FILE_GID(uint32_t flags) {
    return (flags & FILE_MODE_TAG) ? (flags >> 25) & FILE_GID_MAX : 0;
}

static inline uint32_t FILE_MODE(uint32_t flags) {
    return (flags & FILE_MODE_TAG) ? flags & 0777u : 0755u;
}

#endif
