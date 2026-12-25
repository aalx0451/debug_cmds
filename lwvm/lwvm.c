#include <CoreFoundation/CoreFoundation.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <inttypes.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioccom.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <unistd.h>
#include <uuid/uuid.h>
#include <zlib.h>

#include "private.h"

#ifndef PROJECT
    #define PROJECT
#endif
#ifndef PROJECT_VERSION
    #define PROJECT_VERSION
#endif

[[gnu::used]] static const char version_string[] =
    "@(#)PROGRAM:lwvm  PROJECT:" PROJECT "-" PROJECT_VERSION "\n";

static constexpr char lwvm_device_path[] = "/dev/rdisk0";
static constexpr char gpt_device_path[] = "/dev/rdisk0s1";

static constexpr uint32_t lwvm_header_size = 0x1000U;
static constexpr uint32_t lwvm_max_partitions = 8U;
static constexpr uint32_t lwvm_max_chunks = 1024U;
static constexpr uint32_t lwvm_min_block_size = 0x1000U;
static constexpr uint32_t lwvm_max_block_size = 0x4000U;
static constexpr uint64_t lwvm_max_media_size = 1024ULL << 32;
static constexpr uint64_t lwvm_part_area_base_offset = 0x4000ULL;
static constexpr uint32_t lwvm_reserved_tail_chunks = 8U;
static constexpr uint64_t lwvm_attr_effaceable = 1ULL << 48;

static constexpr size_t mbr_disk_signature_offset = 0x1b8U;
static constexpr size_t mbr_size = 512U;
static constexpr uint32_t gpt_header_size = 0x5cU;
static constexpr uint32_t gpt_entry_size = 0x80U;
static constexpr uint32_t gpt_table_bytes = lwvm_max_partitions * gpt_entry_size;

enum : uint16_t {
    CHUNK_HEADER = 0xf000U,
    CHUNK_FREE = 0xf111U,
    CHUNK_INVALID = 0xf3ffU,
};

static constexpr uint16_t chunk_part_mask = 0xf000U;
static constexpr uint16_t chunk_flags_mask = 0x0c00U;
static constexpr uint16_t chunk_offset_mask = 0x03ffU;

static constexpr uuid_t lwvm_type_v1 = {
    0xb1, 0x89, 0xa5, 0x19, 0x4f, 0x59, 0x4b, 0x1d, 0xad, 0x44, 0x1e, 0x12, 0x7a, 0xaf, 0x45, 0x39,
};
static constexpr uuid_t lwvm_type_v2 = {
    0x6a, 0x90, 0x88, 0xcf, 0x8a, 0xfd, 0x63, 0x0a, 0xe3, 0x51, 0xe2, 0x48, 0x87, 0xe0, 0xb9, 0x8b,
};
static constexpr uuid_t hfs_plus_type_uuid = {
    0x48, 0x46, 0x53, 0x00, 0x00, 0x00, 0x11, 0xaa, 0xaa, 0x11, 0x00, 0x30, 0x65, 0x43, 0xec, 0xac,
};
static constexpr uuid_t null_uuid = {};
static constexpr uint8_t gpt_signature[8] = {'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'};

typedef struct {
    uuid_t type;
    uuid_t guid;
    uint64_t start;
    uint64_t end;
    uint64_t attributes;
    uint16_t name[36];
} lwvm_partition_t;

typedef struct {
    uuid_t type;
    uuid_t media_uuid;
    uint64_t media_size;
    uint32_t partition_count;
    uint32_t crc;
    uint8_t reserved[0x1d0];
    lwvm_partition_t partitions[12];
    uint16_t chunks[lwvm_max_chunks];
} lwvm_header_t;

typedef struct {
    uint8_t signature[8];
    uint32_t revision;
    uint32_t header_size;
    uint32_t header_crc32;
    uint32_t reserved;
    uint64_t current_lba;
    uint64_t backup_lba;
    uint64_t first_usable_lba;
    uint64_t last_usable_lba;
    uuid_t disk_guid;
    uint64_t entry_lba;
    uint32_t num_entries;
    uint32_t entry_size;
    uint32_t entry_array_crc32;
} gpt_header_t;

typedef struct {
    uuid_t type_guid;
    uuid_t unique_guid;
    uint64_t first_lba;
    uint64_t last_lba;
    uint64_t attributes;
    uint16_t name[36];
} gpt_entry_t;

typedef struct {
    gpt_header_t hdr;
    gpt_entry_t entries[lwvm_max_partitions];
} lwvm_gpt_t;

typedef struct {
    uint64_t media_size;
    uint64_t logical_size;
    uint64_t chunk_size;
    uint32_t total_chunks;
    uint32_t block_size;
    uint32_t block_shift;
    uint32_t chunk_shift;
} lwvm_geometry_t;

typedef struct {
    int fd;
    const char *path;
    lwvm_geometry_t geom;
    alignas(lwvm_max_block_size) uint8_t io_buf[lwvm_max_block_size];
} lwvm_device_t;

static_assert(sizeof(lwvm_partition_t) == gpt_entry_size);
static_assert(sizeof(lwvm_header_t) == lwvm_header_size);
static_assert(offsetof(gpt_header_t, entry_array_crc32) + sizeof(uint32_t) == gpt_header_size);
static_assert(sizeof(gpt_entry_t) == gpt_entry_size);

static inline bool uuid_equal(const uuid_t a, const uuid_t b)
{
    return memcmp(a, b, sizeof(uuid_t)) == 0;
}

static inline void uuid_swap_gpt(const uuid_t src, uuid_t dst)
{
    uuid_t tmp = {
        src[3], src[2], src[1],  src[0],  src[5],  src[4],  src[7],  src[6],
        src[8], src[9], src[10], src[11], src[12], src[13], src[14], src[15],
    };
    memcpy(dst, tmp, sizeof(uuid_t));
}

static inline bool is_partition_empty(const lwvm_partition_t *p)
{
    static constexpr lwvm_partition_t zero_part = {};
    return memcmp(p, &zero_part, sizeof(zero_part)) == 0;
}

static inline bool is_power_of_two(uint32_t v)
{
    return v != 0U && (v & (v - 1U)) == 0U;
}

static inline uint64_t chunk_span(uint64_t bytes, const lwvm_geometry_t *g)
{
    return bytes ? (((bytes - 1ULL) >> g->chunk_shift) + 1ULL) : 0ULL;
}

static inline uint64_t part_area_start(const lwvm_geometry_t *g)
{
    return lwvm_part_area_base_offset + 2ULL * g->block_size;
}

static bool parse_u64(const char *s, uint64_t *out)
{
    if (!s || *s < '0' || *s > '9')
        return false;

    char *end = nullptr;
    errno = 0;
    unsigned long long val = strtoull(s, &end, 0);
    if (errno == ERANGE || *end != '\0')
        return false;

    *out = (uint64_t)val;
    return true;
}

static bool init_geometry_ex(lwvm_geometry_t *g, uint64_t media_size, uint32_t block_size,
                             bool quiet)
{
    *g = (lwvm_geometry_t){.media_size = media_size, .block_size = block_size};

    if (media_size == 0 || media_size > lwvm_max_media_size) {
        if (!quiet)
            warnx("media size out of range");
        return false;
    }
    if (!is_power_of_two(block_size) || block_size < lwvm_min_block_size ||
        block_size > lwvm_max_block_size) {
        if (!quiet)
            warnx("unsupported block size %u", block_size);
        return false;
    }

    uint32_t chunk_shift = 0;
    while (chunk_shift < 32U && (((uint64_t)lwvm_max_chunks << chunk_shift) < media_size ||
                                 (1ULL << chunk_shift) < block_size)) {
        chunk_shift++;
    }
    if (((uint64_t)lwvm_max_chunks << chunk_shift) < media_size ||
        (1ULL << chunk_shift) < block_size) {
        if (!quiet)
            warnx("media too small or unsupported");
        return false;
    }

    uint64_t total = media_size >> chunk_shift;
    if (total <= lwvm_reserved_tail_chunks || total > lwvm_max_chunks) {
        if (!quiet)
            warnx("media geometry out of supported chunk range");
        return false;
    }

    g->block_shift = (uint32_t)__builtin_ctz(block_size);
    g->chunk_shift = chunk_shift;
    g->chunk_size = 1ULL << chunk_shift;
    g->total_chunks = (uint32_t)total;
    g->logical_size = (uint64_t)(g->total_chunks - lwvm_reserved_tail_chunks) << chunk_shift;
    return true;
}

static bool device_open(lwvm_device_t *dev, const char *path, bool writable, bool lwvm_geom)
{
    *dev = (lwvm_device_t){.fd = -1, .path = path};

    int fd = open(path, writable ? (O_RDWR | O_SHLOCK) : O_RDONLY);
    if (fd < 0) {
        warn("failed to open %s", path);
        return false;
    }

    struct stat sb;
    uint32_t block_size = 0;
    uint64_t block_count = 0, media_size = 0;

    if (fstat(fd, &sb) != 0) {
        warn("failed to stat %s", path);
        goto fail;
    }
    if (!S_ISCHR(sb.st_mode)) {
        warnx("%s is not a suitable device (try /dev/rdisk*)", path);
        goto fail;
    }
    if (ioctl(fd, DKIOCGETBLOCKSIZE, &block_size) != 0 ||
        ioctl(fd, DKIOCGETBLOCKCOUNT, &block_count) != 0) {
        warn("block geometry ioctl failed on %s", path);
        goto fail;
    }
    if (!is_power_of_two(block_size) || block_count == 0 || block_size < lwvm_min_block_size ||
        block_size > lwvm_max_block_size ||
        __builtin_mul_overflow(block_count, (uint64_t)block_size, &media_size)) {
        warnx("device %s has unsupported geometry", path);
        goto fail;
    }

    if (lwvm_geom) {
        if (!init_geometry_ex(&dev->geom, media_size, block_size, false))
            goto fail;
    } else {
        dev->geom.media_size = media_size;
        dev->geom.block_size = block_size;
        dev->geom.block_shift = (uint32_t)__builtin_ctz(block_size);
    }

    dev->fd = fd;
    return true;

fail:
    close(fd);
    return false;
}

static void device_close(lwvm_device_t *dev)
{
    if (dev->fd >= 0) {
        close(dev->fd);
        dev->fd = -1;
    }
}

static bool rw_block(lwvm_device_t *dev, void *data, size_t len, off_t off, bool write,
                     const char *label)
{
    uint32_t bs = dev->geom.block_size;
    if (len > bs || (len > 0 && !data)) {
        warnx("internal error: invalid buffer for %s", label);
        return false;
    }

    if (write) {
        if (len < bs)
            memset(dev->io_buf + len, 0, bs - len);
        if (len > 0)
            memcpy(dev->io_buf, data, len);
    }

    for (size_t done = 0; done < bs;) {
        ssize_t n = write ? pwrite(dev->fd, dev->io_buf + done, bs - done, off + (off_t)done)
                          : pread(dev->fd, dev->io_buf + done, bs - done, off + (off_t)done);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            warn("failed to %s %s (%s)", write ? "write" : "read", label, dev->path);
            return false;
        }
        if (n == 0) {
            warnx("unexpected EOF on %s (%s)", label, dev->path);
            return false;
        }
        done += (size_t)n;
    }

    if (!write && len > 0)
        memcpy(data, dev->io_buf, len);

    return true;
}

static void device_unmap(lwvm_device_t *dev, uint64_t offset, uint64_t length)
{
    if (length == 0)
        return;

    dk_extent_t extent = {.offset = offset, .length = length};
    dk_unmap_t unmap = {.extents = &extent, .extentsCount = 1};
    if (ioctl(dev->fd, DKIOCUNMAP, &unmap) != 0 && errno != ENOTSUP)
        warn("DKIOCUNMAP failed");
}

static uint32_t compute_lwvm_crc(const lwvm_header_t *hdr)
{
    static constexpr uint8_t zero_crc[sizeof(hdr->crc)] = {};
    constexpr size_t crc_off = offsetof(lwvm_header_t, crc);
    constexpr size_t tail_off = crc_off + sizeof(hdr->crc);
    const uint8_t *raw = (const uint8_t *)hdr;

    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, raw, (uInt)crc_off);
    crc = crc32(crc, zero_crc, (uInt)sizeof(zero_crc));
    crc = crc32(crc, raw + tail_off, (uInt)(sizeof(*hdr) - tail_off));
    return (uint32_t)crc;
}

static bool validate_partition(const lwvm_geometry_t *g, const lwvm_header_t *hdr, uint32_t i,
                               bool quiet)
{
    const lwvm_partition_t *p = &hdr->partitions[i];
    uint64_t min_start = part_area_start(g);

    if (uuid_equal(p->type, null_uuid) || uuid_equal(p->guid, null_uuid)) {
        if (!quiet)
            warnx("partition %u has zero type/identity", i);
        return false;
    }
    if (p->start >= p->end || p->start < min_start || p->end > min_start + g->logical_size) {
        if (!quiet)
            warnx("partition %u bounds out of range", i);
        return false;
    }
    if (((p->start | p->end) & (g->block_size - 1ULL)) != 0) {
        if (!quiet)
            warnx("partition %u start/end not block aligned", i);
        return false;
    }
    for (uint32_t j = 0; j < i; j++) {
        if (p->end > hdr->partitions[j].start && p->start < hdr->partitions[j].end) {
            if (!quiet)
                warnx("partition %u overlaps partition %u", i, j);
            return false;
        }
    }
    if (chunk_span(p->end - p->start, g) > lwvm_max_chunks) {
        if (!quiet)
            warnx("partition %u exceeds maximum chunks", i);
        return false;
    }
    return true;
}

static bool check_lwvm_ex(const lwvm_geometry_t *g, const lwvm_header_t *hdr, bool quiet)
{
    if (!uuid_equal(hdr->type, lwvm_type_v1) && !uuid_equal(hdr->type, lwvm_type_v2)) {
        if (!quiet)
            warnx("media header mismatch");
        return false;
    }
    if (hdr->media_size != g->media_size) {
        if (!quiet)
            warnx("media size mismatch");
        return false;
    }
    if (hdr->partition_count > lwvm_max_partitions) {
        if (!quiet)
            warnx("illegal partition count");
        return false;
    }

    uint8_t seen[lwvm_max_partitions][lwvm_max_chunks] = {};
    for (uint32_t c = 1; c < g->total_chunks; c++) {
        uint16_t e = hdr->chunks[c];
        uint32_t part = e >> 12;
        if ((e & chunk_flags_mask) == 0 && part < lwvm_max_partitions) {
            uint32_t off = e & chunk_offset_mask;
            if (seen[part][off] < 2U)
                seen[part][off]++;
        }
    }

    for (uint32_t i = 0; i < hdr->partition_count; i++) {
        if (!validate_partition(g, hdr, i, quiet))
            return false;
        uint32_t nchunks =
            (uint32_t)chunk_span(hdr->partitions[i].end - hdr->partitions[i].start, g);
        for (uint32_t j = 0; j < nchunks; j++) {
            if (seen[i][j] != 1U) {
                if (!quiet)
                    warnx("partition %u missing or duplicate chunk 0x%04x", i, j);
                return false;
            }
        }
    }

    for (uint32_t i = hdr->partition_count; i < lwvm_max_partitions; i++) {
        if (!is_partition_empty(&hdr->partitions[i])) {
            if (!quiet)
                warnx("partition %u orphaned", i);
            return false;
        }
    }

    if (hdr->chunks[0] != CHUNK_HEADER) {
        if (!quiet)
            warnx("chunk zero not marked reserved");
        return false;
    }

    for (uint32_t c = 1; c < g->total_chunks; c++) {
        uint16_t e = hdr->chunks[c];
        if (e == CHUNK_FREE)
            continue;
        uint32_t part = e >> 12;
        if ((e & chunk_flags_mask) != 0 || part >= hdr->partition_count) {
            if (!quiet)
                warnx("chunk 0x%04x claims invalid partition (0x%04x)", c, e);
            return false;
        }
        const lwvm_partition_t *p = &hdr->partitions[part];
        if (((uint64_t)(e & chunk_offset_mask) << g->chunk_shift) >= (p->end - p->start)) {
            if (!quiet)
                warnx("chunk 0x%04x assigned past partition %u end", c, part);
            return false;
        }
    }

    for (uint32_t c = g->total_chunks; c < lwvm_max_chunks; c++) {
        if (hdr->chunks[c] != CHUNK_INVALID) {
            if (!quiet)
                warnx("chunk 0x%04x not invalid (0x%04x)", c, hdr->chunks[c]);
            return false;
        }
    }
    return true;
}

static inline bool check_lwvm(const lwvm_geometry_t *g, const lwvm_header_t *hdr)
{
    return check_lwvm_ex(g, hdr, false);
}

static bool read_lwvm(lwvm_device_t *dev, lwvm_header_t *hdr, bool *needs_sync)
{
    off_t backup_off = (off_t)(dev->geom.chunk_size - dev->geom.block_size);
    bool has_backup = (backup_off > 0);
    static const char *const labels[2] = {"main header", "backup header"};
    lwvm_header_t copies[2] = {};
    bool ok[2] = {}, v1[2] = {}, v2[2] = {}, saw_read = false, saw_corrupt = false;

    *needs_sync = false;
    for (int i = 0; i < (has_backup ? 2 : 1); i++) {
        ok[i] = rw_block(dev, &copies[i], sizeof(copies[i]), i ? backup_off : 0, false, labels[i]);
        if (!ok[i])
            continue;
        saw_read = true;
        if (uuid_equal(copies[i].type, lwvm_type_v2)) {
            v2[i] = (copies[i].crc == compute_lwvm_crc(&copies[i]));
            saw_corrupt |= !v2[i];
        } else {
            v1[i] = uuid_equal(copies[i].type, lwvm_type_v1);
        }
    }

    int pick = -1;
    if (v2[0])
        pick = 0;
    else if (has_backup && v2[1])
        pick = 1;
    else if (v1[0])
        pick = (has_backup && v1[1] && !check_lwvm_ex(&dev->geom, &copies[0], true) &&
                check_lwvm_ex(&dev->geom, &copies[1], true))
                   ? 1
                   : 0;
    else if (has_backup && v1[1])
        pick = 1;

    if (pick >= 0) {
        *hdr = copies[pick];
        *needs_sync =
            (pick == 1) || (has_backup && (!ok[1] || (v2[0] && !v2[1]) ||
                                           memcmp(&copies[0], &copies[1], sizeof(copies[0])) != 0));
        return true;
    }

    warnx(saw_corrupt ? "media header(s) corrupt"
          : saw_read  ? "media header not found or not supported"
                      : "could not read media header");
    return false;
}

static bool write_lwvm(lwvm_device_t *dev, lwvm_header_t *hdr, bool unmap_gap)
{
    if (uuid_equal(hdr->type, lwvm_type_v2))
        hdr->crc = compute_lwvm_crc(hdr);

    if (!rw_block(dev, hdr, sizeof(*hdr), 0, true, "main header"))
        return false;

    off_t backup_off = (off_t)(dev->geom.chunk_size - dev->geom.block_size);
    if (backup_off > 0) {
        if (!rw_block(dev, hdr, sizeof(*hdr), backup_off, true, "backup header"))
            return false;
        if (unmap_gap && dev->geom.chunk_size > 2ULL * dev->geom.block_size) {
            device_unmap(dev, dev->geom.block_size,
                         dev->geom.chunk_size - 2ULL * dev->geom.block_size);
        }
    }
    return true;
}

static bool open_lwvm(lwvm_device_t *dev, lwvm_header_t *hdr, bool writable, bool *needs_sync)
{
    if (!device_open(dev, lwvm_device_path, writable, true))
        return false;

    if (!read_lwvm(dev, hdr, needs_sync)) {
        device_close(dev);
        return false;
    }
    return true;
}

static bool repair_lwvm(const lwvm_geometry_t *g, lwvm_header_t *hdr, bool safe)
{
    if (!uuid_equal(hdr->type, lwvm_type_v1) && !uuid_equal(hdr->type, lwvm_type_v2)) {
        warnx("media header mismatch");
        return false;
    }
    if (hdr->media_size != g->media_size) {
        lwvm_geometry_t old_geom;
        bool old_valid = init_geometry_ex(&old_geom, hdr->media_size, g->block_size, true);
        if (!old_valid || old_geom.chunk_shift != g->chunk_shift) {
            if (safe) {
                warnx("media size change alters or invalidates chunk geometry; "
                      "refusing repair without -force");
                return false;
            }
            if (old_valid) {
                warnx("warning: chunk size changed (0x%" PRIx64 " -> 0x%" PRIx64 ")",
                      old_geom.chunk_size, g->chunk_size);
            }
        }
        if (hdr->media_size > g->media_size && safe) {
            warnx("media size smaller than required by header");
            return false;
        }
        warnx("adjusting header media size");
        hdr->media_size = g->media_size;
    }
    if (hdr->partition_count > lwvm_max_partitions) {
        if (safe) {
            warnx("illegal partition count");
            return false;
        }
        warnx("fixing illegal partition count");
        hdr->partition_count = lwvm_max_partitions;
    }

    for (uint32_t i = 0; i < hdr->partition_count; i++) {
        if (!validate_partition(g, hdr, i, false)) {
            if (safe)
                return false;
            warnx("deleting partition(s) from %u", i);
            hdr->partition_count = i;
            memset(&hdr->partitions[i], 0, (lwvm_max_partitions - i) * sizeof(lwvm_partition_t));
            break;
        }

        lwvm_partition_t *p = &hdr->partitions[i];
        uint32_t nchunks = (uint32_t)chunk_span(p->end - p->start, g);
        uint16_t tag = (uint16_t)(i << 12);
        uint8_t state[lwvm_max_chunks] = {};

        for (uint32_t c = 1; c < g->total_chunks; c++) {
            uint16_t e = hdr->chunks[c];
            if ((e & (chunk_part_mask | chunk_flags_mask)) != tag)
                continue;
            uint32_t off = e & chunk_offset_mask;
            if (off >= nchunks)
                continue;
            if (state[off] == 0) {
                state[off] = 1;
            } else {
                state[off] = 2;
                if (!safe)
                    hdr->chunks[c] = CHUNK_FREE;
            }
        }

        bool truncated_table = false;
        for (uint32_t j = 0; j < nchunks; j++) {
            if (safe && state[j] != 1U) {
                warnx("partition %u %s chunk 0x%04x", i, (state[j] == 2U) ? "duplicate" : "missing",
                      j);
                return false;
            }
            if (!safe && state[j] == 0U) {
                if (j == 0) {
                    warnx("deleting partition(s) from %u", i);
                    hdr->partition_count = i;
                    memset(&hdr->partitions[i], 0,
                           (lwvm_max_partitions - i) * sizeof(lwvm_partition_t));
                    truncated_table = true;
                } else {
                    p->end = p->start + ((uint64_t)j << g->chunk_shift);
                    warnx("truncated partition %u at missing chunk 0x%04x", i, j);
                }
                break;
            }
        }
        if (truncated_table)
            break;
    }

    for (uint32_t i = hdr->partition_count; i < lwvm_max_partitions; i++) {
        if (!is_partition_empty(&hdr->partitions[i])) {
            if (safe) {
                warnx("partition %u orphaned", i);
                return false;
            }
            warnx("clearing orphaned partition %u", i);
            hdr->partitions[i] = (lwvm_partition_t){};
        }
    }

    if (hdr->chunks[0] != CHUNK_HEADER) {
        warnx("fixing chunk0 assignment");
        hdr->chunks[0] = CHUNK_HEADER;
    }

    for (uint32_t c = 1; c < g->total_chunks; c++) {
        uint16_t e = hdr->chunks[c];
        if (e == CHUNK_FREE)
            continue;
        uint32_t part = e >> 12;
        if ((e & chunk_flags_mask) != 0 || part >= hdr->partition_count ||
            ((uint64_t)(e & chunk_offset_mask) << g->chunk_shift) >=
                (hdr->partitions[part].end - hdr->partitions[part].start)) {
            warnx("reclaiming invalid chunk 0x%04x", c);
            hdr->chunks[c] = CHUNK_FREE;
        }
    }

    for (uint32_t c = g->total_chunks; c < lwvm_max_chunks; c++)
        hdr->chunks[c] = CHUNK_INVALID;

    return true;
}

static bool read_virtual_gpt(lwvm_device_t *dev, lwvm_gpt_t *gpt)
{
    uint8_t pmbr[mbr_size] = {};
    if (!rw_block(dev, pmbr, sizeof(pmbr), 0, false, "PMBR"))
        return false;

    uint32_t sig = 0;
    memcpy(&sig, pmbr + mbr_disk_signature_offset, sizeof(sig));
    if (sig != 'LwVM') {
        warnx("%s not managed by LwVM", dev->path);
        return false;
    }
    if (!rw_block(dev, &gpt->hdr, gpt_header_size, (off_t)dev->geom.block_size, false,
                  "GPT header")) {
        return false;
    }

    uint64_t total_lbas = dev->geom.media_size >> dev->geom.block_shift;
    if (memcmp(gpt->hdr.signature, gpt_signature, sizeof(gpt_signature)) != 0 ||
        gpt->hdr.header_size != gpt_header_size || gpt->hdr.entry_size != gpt_entry_size ||
        gpt->hdr.num_entries > lwvm_max_partitions || gpt->hdr.current_lba != 1 ||
        gpt->hdr.entry_lba != 2 || gpt->hdr.first_usable_lba < 3 ||
        gpt->hdr.first_usable_lba > gpt->hdr.last_usable_lba ||
        gpt->hdr.last_usable_lba >= total_lbas) {
        warnx("%s has invalid GPT header", dev->path);
        return false;
    }

    uint32_t saved_hdr_crc = gpt->hdr.header_crc32;
    gpt->hdr.header_crc32 = 0;
    uint32_t calc_hdr_crc = (uint32_t)crc32(0, (const Bytef *)&gpt->hdr, gpt_header_size);
    gpt->hdr.header_crc32 = saved_hdr_crc;
    if (calc_hdr_crc != saved_hdr_crc) {
        warnx("%s has corrupt GPT header CRC", dev->path);
        return false;
    }

    if (!rw_block(dev, gpt->entries, gpt_table_bytes, (off_t)(2ULL * dev->geom.block_size), false,
                  "GPT table")) {
        return false;
    }

    size_t table_bytes = (size_t)gpt->hdr.num_entries * sizeof(gpt_entry_t);
    if ((uint32_t)crc32(0, (const Bytef *)gpt->entries, (uInt)table_bytes) !=
        gpt->hdr.entry_array_crc32) {
        warnx("%s has corrupt GPT entry array CRC", dev->path);
        return false;
    }
    return true;
}

static bool write_virtual_gpt(lwvm_device_t *dev, lwvm_gpt_t *gpt)
{
    if (gpt->hdr.num_entries < lwvm_max_partitions) {
        memset(&gpt->entries[gpt->hdr.num_entries], 0,
               (size_t)(lwvm_max_partitions - gpt->hdr.num_entries) * sizeof(gpt_entry_t));
    }
    size_t table_bytes = (size_t)gpt->hdr.num_entries * sizeof(gpt_entry_t);
    gpt->hdr.entry_array_crc32 = (uint32_t)crc32(0, (const Bytef *)gpt->entries, (uInt)table_bytes);
    gpt->hdr.header_crc32 = 0;
    gpt->hdr.header_crc32 = (uint32_t)crc32(0, (const Bytef *)&gpt->hdr, gpt_header_size);

    return rw_block(dev, &gpt->hdr, gpt_header_size, (off_t)dev->geom.block_size, true,
                    "GPT header") &&
           rw_block(dev, gpt->entries, gpt_table_bytes, (off_t)(2ULL * dev->geom.block_size), true,
                    "GPT table");
}

static bool adjust_gpt(lwvm_gpt_t *gpt, uint32_t part, uint64_t new_blocks)
{
    uint32_t n = gpt->hdr.num_entries;
    if (part > n || part >= lwvm_max_partitions) {
        warnx("cannot adjust partition %u - out of range", part + 1U);
        return false;
    }

    gpt_entry_t work[lwvm_max_partitions];
    memcpy(work, gpt->entries, sizeof(work));

    bool creating = (part == n);
    if (creating) {
        if (new_blocks == 0) {
            warnx("cannot create zero-sized partition");
            return false;
        }
        work[part] = (gpt_entry_t){};
        uuid_swap_gpt(hfs_plus_type_uuid, work[part].type_guid);
        uuid_t tmp_guid;
        uuid_generate(tmp_guid);
        uuid_swap_gpt(tmp_guid, work[part].unique_guid);
        static constexpr uint16_t new_name[] = {'N', 'e', 'w', 0};
        memcpy(work[part].name, new_name, sizeof(new_name));
        n++;
    } else if (new_blocks == 0) {
        memmove(&work[part], &work[part + 1], (size_t)(n - part - 1) * sizeof(work[0]));
        work[--n] = (gpt_entry_t){};
    }

    uint32_t existing = creating ? (n - 1U) : n;
    uint64_t spans[lwvm_max_partitions] = {};
    uint32_t order[lwvm_max_partitions] = {};

    for (uint32_t i = 0; i < existing; i++) {
        if (!creating && new_blocks != 0 && i == part) {
            spans[i] = new_blocks - 1ULL;
        } else {
            if (work[i].last_lba < work[i].first_lba) {
                warnx("partition %u has inverted LBA range", i + 1U);
                return false;
            }
            spans[i] = work[i].last_lba - work[i].first_lba;
        }
        uint32_t j = i;
        while (j > 0 && work[order[j - 1]].first_lba > work[i].first_lba) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = i;
    }
    if (creating) {
        spans[part] = new_blocks - 1ULL;
        order[existing] = part;
    }

    uint64_t cur = gpt->hdr.first_usable_lba;
    uint64_t limit = gpt->hdr.last_usable_lba;
    bool full = false;

    for (uint32_t i = 0; i < n; i++) {
        gpt_entry_t *e = &work[order[i]];
        uint64_t span = spans[order[i]];
        if (full || cur > limit || span > limit - cur) {
            uint64_t over = 0;
            if (full) {
                over = (span == UINT64_MAX) ? UINT64_MAX : (span + 1ULL);
            } else if (cur > limit) {
                if (__builtin_add_overflow(cur - limit, span, &over))
                    over = UINT64_MAX;
            } else {
                over = span - (limit - cur);
            }
            warnx("new layout does not fit, overflows by 0x%" PRIx64 " blocks", over);
            return false;
        }
        e->first_lba = cur;
        e->last_lba = cur + span;
        full = (e->last_lba == UINT64_MAX);
        cur = full ? UINT64_MAX : (e->last_lba + 1ULL);
    }

    memcpy(gpt->entries, work, sizeof(work));
    gpt->hdr.num_entries = n;
    return true;
}

static bool find_mounted_hfs(const uuid_t gpt_guid, char *mount_path, size_t cap)
{
    uuid_t be;
    uuid_swap_gpt(gpt_guid, be);
    char target_uuid[37];
    uuid_unparse(be, target_uuid);

    int n = getfsstat(nullptr, 0, MNT_NOWAIT);
    if (n <= 0)
        return false;

    size_t cap_n = (size_t)n + 8U;
    struct statfs *mnts = nullptr;
    for (int tries = 0; tries < 3; tries++) {
        size_t max_n = (size_t)(INT_MAX / sizeof(*mnts));
        if (cap_n > max_n)
            cap_n = max_n;
        struct statfs *tmp = realloc(mnts, cap_n * sizeof(*mnts));
        if (!tmp) {
            free(mnts);
            return false;
        }
        mnts = tmp;
        n = getfsstat(mnts, (int)(cap_n * sizeof(*mnts)), MNT_NOWAIT);
        if (n <= 0 || (size_t)n < cap_n || cap_n == max_n)
            break;
        cap_n *= 2U;
    }

    bool found = false;
    for (int i = 0; i < n && !found; i++) {
        if (strcmp(mnts[i].f_fstypename, "hfs") != 0)
            continue;
        const char *slash = strrchr(mnts[i].f_mntfromname, '/');
        const char *bsd = slash ? (slash + 1) : mnts[i].f_mntfromname;
        if (*bsd == '\0')
            continue;

        CFMutableDictionaryRef match = IOBSDNameMatching(MACH_PORT_NULL, 0, bsd);
        io_service_t svc =
            match ? IOServiceGetMatchingService(MACH_PORT_NULL, match) : IO_OBJECT_NULL;
        if (svc == IO_OBJECT_NULL)
            continue;

        CFTypeRef prop =
            IORegistryEntryCreateCFProperty(svc, CFSTR("UUID"), kCFAllocatorDefault, 0);
        IOObjectRelease(svc);
        if (!prop)
            continue;

        char dev_uuid[37] = {};
        if (CFGetTypeID(prop) == CFStringGetTypeID() &&
            CFStringGetCString((CFStringRef)prop, dev_uuid, sizeof(dev_uuid),
                               kCFStringEncodingUTF8) &&
            strcasecmp(dev_uuid, target_uuid) == 0) {
            strlcpy(mount_path, mnts[i].f_mntonname, cap);
            found = true;
        }
        CFRelease(prop);
    }

    free(mnts);
    return found;
}

static void usage(FILE *out);

static int cmd_help(int argc, [[maybe_unused]] char **argv)
{
    if (argc != 0)
        return -1;

    usage(stdout);
    return EXIT_SUCCESS;
}

static int cmd_info(int argc, char **argv)
{
    bool debug = (argc == 1 && strcmp(argv[0], "-debug") == 0);
    if (!debug && argc != 0)
        return -1;

    lwvm_device_t dev;
    lwvm_header_t hdr;
    bool needs_sync = false;
    if (!open_lwvm(&dev, &hdr, false, &needs_sync))
        return EXIT_FAILURE;
    device_close(&dev);

    if (needs_sync)
        warnx("warning: main and backup headers are out of sync or one copy is corrupt");
    if (!check_lwvm(&dev.geom, &hdr) && !debug) {
        warnx("media header invalid");
        return EXIT_FAILURE;
    }

    char uuid_str[40];
    uuid_unparse_lower(hdr.type, uuid_str);
    const char *ver = uuid_equal(hdr.type, lwvm_type_v1)   ? "version 1"
                      : uuid_equal(hdr.type, lwvm_type_v2) ? "version 2"
                                                           : "unknown version";
    puts("Media header:");
    printf("    LwVM UUID    %s (%s)\n", uuid_str, ver);
    uuid_unparse_lower(hdr.media_uuid, uuid_str);
    printf("    Media UUID   %s\n", uuid_str);
    printf("    Media size   0x%016" PRIx64 "\n", hdr.media_size);
    printf("    Partitions   %u\n", hdr.partition_count);

    puts("Derived geometry:");
    printf("    Logical size 0x%016" PRIx64 " (overhead 0x%" PRIx64 ")\n", dev.geom.logical_size,
           dev.geom.media_size - dev.geom.logical_size);
    printf("    Block size   0x%08x (shift %u)\n", dev.geom.block_size, dev.geom.block_shift);
    printf("    Chunk size   0x%08" PRIx64 " (shift %u)\n", dev.geom.chunk_size,
           dev.geom.chunk_shift);
    printf("    Total chunks 0x%08x\n", dev.geom.total_chunks);

    puts("Partitions:");
    uint32_t active_parts =
        (hdr.partition_count <= lwvm_max_partitions) ? hdr.partition_count : lwvm_max_partitions;
    uint32_t limit = debug ? lwvm_max_partitions : active_parts;
    for (uint32_t i = 0; i < limit; i++) {
        const lwvm_partition_t *p = &hdr.partitions[i];
        uuid_unparse_lower(p->type, uuid_str);
        printf("    %u:  type UUID   %s\n", i, uuid_str);
        uuid_unparse_lower(p->guid, uuid_str);
        printf("        this UUID   %s\n", uuid_str);
        printf("        start       0x%016" PRIx64 "\n", p->start);
        uint64_t span = (p->end > p->start) ? chunk_span(p->end - p->start, &dev.geom) : 0ULL;
        printf("        end         0x%016" PRIx64 " (0x%" PRIx64 " chunks)\n", p->end, span);
        uint64_t extra_attrs = p->attributes & ~lwvm_attr_effaceable;
        fputs("        attributes", stdout);
        if (p->attributes & lwvm_attr_effaceable)
            fputs("  effaceable", stdout);
        if (extra_attrs)
            printf("%s0x%" PRIx64, (p->attributes & lwvm_attr_effaceable) ? " " : "  ",
                   extra_attrs);
        putchar('\n');
    }

    puts("Chunk map:");
    uint32_t part_counts[lwvm_max_partitions] = {};
    uint32_t hdr_cnt = 0, free_cnt = 0, inv_cnt = 0, bad_cnt = 0;
    for (uint32_t i = 0; i < lwvm_max_chunks; i++) {
        uint16_t v = hdr.chunks[i];
        if (debug) {
            if ((i & 0x0fU) == 0)
                printf("0x%04x:", i);
            printf(" %04x%s", v, ((i + 1U) & 0x0fU) ? "" : "\n");
        }
        if (i >= dev.geom.total_chunks) {
            if (v == CHUNK_INVALID)
                inv_cnt++;
            else
                bad_cnt++;
        } else if (i == 0) {
            if (v == CHUNK_HEADER)
                hdr_cnt++;
            else
                bad_cnt++;
        } else if (v == CHUNK_FREE) {
            free_cnt++;
        } else if ((v & chunk_flags_mask) != 0 || (v >> 12) >= active_parts) {
            bad_cnt++;
        } else {
            part_counts[v >> 12]++;
        }
    }

    printf(
        "    header:       %u\n    free:         %u\n    invalid:      %u\n    corrupt:      %u\n",
        hdr_cnt, free_cnt, inv_cnt, bad_cnt);
    for (uint32_t i = 0; i < lwvm_max_partitions; i++) {
        if (part_counts[i] > 0)
            printf("    partition %u:  %u\n", i, part_counts[i]);
    }
    return EXIT_SUCCESS;
}

static int cmd_check(int argc, [[maybe_unused]] char **argv)
{
    if (argc != 0)
        return -1;

    lwvm_device_t dev;
    lwvm_header_t hdr;
    bool needs_sync = false;
    if (!open_lwvm(&dev, &hdr, false, &needs_sync))
        return EXIT_FAILURE;

    bool ok = check_lwvm(&dev.geom, &hdr);
    if (needs_sync) {
        warnx("main and backup headers are out of sync or one copy is corrupt");
        ok = false;
    }
    device_close(&dev);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

static int cmd_init(int argc, [[maybe_unused]] char **argv)
{
    if (argc != 0)
        return -1;

    lwvm_device_t dev;
    if (!device_open(&dev, lwvm_device_path, true, true))
        return EXIT_FAILURE;

    lwvm_header_t hdr = {};
    uuid_copy(hdr.type, lwvm_type_v2);
    uuid_generate(hdr.media_uuid);
    hdr.media_size = dev.geom.media_size;
    hdr.partition_count = 1;
    hdr.chunks[0] = CHUNK_HEADER;

    lwvm_partition_t *p0 = &hdr.partitions[0];
    uuid_copy(p0->type, hfs_plus_type_uuid);
    uuid_generate(p0->guid);
    p0->start = part_area_start(&dev.geom);
    p0->end = p0->start + dev.geom.logical_size;
    static constexpr uint16_t default_name[] = {'L', 'w', 'V', 'M', 0};
    memcpy(p0->name, default_name, sizeof(default_name));

    uint64_t used_end_u64 = chunk_span(dev.geom.logical_size, &dev.geom) + 1ULL;
    uint32_t used_end =
        (used_end_u64 > dev.geom.total_chunks) ? dev.geom.total_chunks : (uint32_t)used_end_u64;
    for (uint32_t c = 1; c < used_end; c++)
        hdr.chunks[c] = (uint16_t)(c - 1U);
    for (uint32_t c = used_end; c < dev.geom.total_chunks; c++)
        hdr.chunks[c] = CHUNK_FREE;
    for (uint32_t c = dev.geom.total_chunks; c < lwvm_max_chunks; c++)
        hdr.chunks[c] = CHUNK_INVALID;

    int rc = EXIT_FAILURE;
    if (!check_lwvm(&dev.geom, &hdr)) {
        warnx("generated header failed check, not writing");
    } else if (write_lwvm(&dev, &hdr, true)) {
        if (dev.geom.media_size > dev.geom.chunk_size)
            device_unmap(&dev, dev.geom.chunk_size, dev.geom.media_size - dev.geom.chunk_size);
        rc = EXIT_SUCCESS;
    }
    device_close(&dev);
    return rc;
}

static int cmd_repair(int argc, char **argv)
{
    bool safe = !(argc == 1 && strcmp(argv[0], "-force") == 0);
    if (safe && argc != 0)
        return -1;

    lwvm_device_t dev;
    lwvm_header_t hdr;
    bool needs_sync = false;
    if (!open_lwvm(&dev, &hdr, true, &needs_sync))
        return EXIT_FAILURE;

    int rc = EXIT_FAILURE;
    warnx("doing check pass...");
    if (check_lwvm(&dev.geom, &hdr)) {
        if (!needs_sync) {
            warnx("repair not required.");
            rc = EXIT_SUCCESS;
        } else {
            warnx("restoring out-of-sync/corrupt header copy...");
            if (write_lwvm(&dev, &hdr, true))
                rc = EXIT_SUCCESS;
        }
    } else if (!repair_lwvm(&dev.geom, &hdr, safe)) {
        warnx("repair failed");
    } else if (!check_lwvm(&dev.geom, &hdr)) {
        warnx("internal repair error - repaired header fails check");
    } else if (write_lwvm(&dev, &hdr, true)) {
        rc = EXIT_SUCCESS;
    }

    device_close(&dev);
    return rc;
}

static int cmd_upgrade(int argc, [[maybe_unused]] char **argv)
{
    if (argc != 0)
        return -1;

    lwvm_device_t dev;
    lwvm_header_t hdr;
    bool needs_sync = false;
    if (!open_lwvm(&dev, &hdr, true, &needs_sync))
        return EXIT_FAILURE;

    int rc = EXIT_FAILURE;
    if (uuid_equal(hdr.type, lwvm_type_v2)) {
        if (needs_sync) {
            warnx("volume format is current, but header copies are out of sync; run repair");
        } else {
            warnx("volume format is current");
            rc = EXIT_SUCCESS;
        }
    } else if (!uuid_equal(hdr.type, lwvm_type_v1)) {
        warnx("format not recognised");
    } else if (!check_lwvm(&dev.geom, &hdr)) {
        warnx("v1 volume header failed integrity check; run repair first");
    } else {
        warnx("upgrading v1 -> v2");
        uuid_copy(hdr.type, lwvm_type_v2);
        hdr.crc = 0;
        if (write_lwvm(&dev, &hdr, true))
            rc = EXIT_SUCCESS;
    }

    device_close(&dev);
    return rc;
}

static int cmd_adjust(int argc, char **argv)
{
    bool force = false;
    if (argc > 0 && strcmp(argv[0], "-force") == 0) {
        force = true;
        argc--;
        argv++;
    }
    if (argc != 2)
        return -1;

    lwvm_device_t dev;
    if (!device_open(&dev, gpt_device_path, true, false))
        return EXIT_FAILURE;

    int rc = EXIT_FAILURE;
    lwvm_gpt_t gpt = {};
    if (!read_virtual_gpt(&dev, &gpt))
        goto out;

    uint64_t part64 = 0, new_blocks = 0, new_bytes = 0, old_bytes = 0;
    if (!parse_u64(argv[0], &part64) || part64 == 0 ||
        part64 > (uint64_t)gpt.hdr.num_entries + 1ULL || part64 > lwvm_max_partitions) {
        warnx("bad partition number");
        goto out;
    }
    if (!parse_u64(argv[1], &new_blocks) ||
        __builtin_mul_overflow(new_blocks, (uint64_t)dev.geom.block_size, &new_bytes)) {
        warnx("bad adjustment parameter");
        goto out;
    }

    uint32_t part = (uint32_t)(part64 - 1ULL);
    bool mounted = false;
    char mnt_path[MAXPATHLEN] = {};

    if (part < gpt.hdr.num_entries) {
        const gpt_entry_t *e = &gpt.entries[part];
        if (e->last_lba < e->first_lba || (e->last_lba - e->first_lba) == UINT64_MAX ||
            __builtin_mul_overflow((e->last_lba - e->first_lba) + 1ULL,
                                   (uint64_t)dev.geom.block_size, &old_bytes)) {
            warnx("partition %" PRIu64 " has invalid LBA range", part64);
            goto out;
        }
        mounted = find_mounted_hfs(e->unique_guid, mnt_path, sizeof(mnt_path));
        if (!mounted && new_blocks != 0) {
            warnx("filesystem must be mounted");
            goto out;
        }
    }

    if (mounted && new_bytes == 0) {
        warnx("can't delete partition %" PRIu64 ", currently mounted on %s", part64, mnt_path);
        goto out;
    }

    lwvm_gpt_t new_gpt = gpt;
    if (!adjust_gpt(&new_gpt, part, new_blocks))
        goto out;

    for (uint32_t i = 0; i < gpt.hdr.num_entries; i++) {
        const gpt_entry_t *old_e = &gpt.entries[i];
        for (uint32_t k = 0; k < new_gpt.hdr.num_entries; k++) {
            const gpt_entry_t *new_e = &new_gpt.entries[k];
            if (!uuid_equal(old_e->unique_guid, new_e->unique_guid))
                continue;

            bool relocated = (i == part) ? (old_e->first_lba != new_e->first_lba)
                                         : (old_e->first_lba != new_e->first_lba ||
                                            old_e->last_lba != new_e->last_lba);
            if (relocated) {
                char other_mnt[MAXPATHLEN] = {};
                if (find_mounted_hfs(old_e->unique_guid, other_mnt, sizeof(other_mnt))) {
                    if (!force) {
                        warnx("cannot relocate partition %u while mounted on %s "
                              "(use -force to override)",
                              i + 1U, other_mnt);
                        goto out;
                    }
                    warnx("warning: relocating partition %u while mounted on %s", i + 1U,
                          other_mnt);
                }
            }
            break;
        }
    }

    bool shrunk_fs = false;
    if (mounted && new_bytes < old_bytes) {
        warnx("shrinking HFS filesystem on %s from %" PRIu64 " to %" PRIu64, mnt_path, old_bytes,
              new_bytes);
        if (fsctl(mnt_path, HFSIOC_RESIZE_VOLUME, &new_bytes, 0) != 0) {
            warn("HFS resize failed on %s", mnt_path);
            goto out;
        }
        shrunk_fs = true;
    }

    bool wrote = write_virtual_gpt(&dev, &new_gpt);
    device_close(&dev);
    if (!wrote) {
        if (shrunk_fs) {
            warnx("GPT write failed after shrink; restoring filesystem size on %s", mnt_path);
            if (fsctl(mnt_path, HFSIOC_RESIZE_VOLUME, &old_bytes, 0) != 0)
                warn("failed to restore HFS size on %s", mnt_path);
        }
        return EXIT_FAILURE;
    }

    if (mounted && new_bytes > old_bytes) {
        warnx("expanding HFS filesystem on %s to %" PRIu64, mnt_path, new_bytes);
        if (fsctl(mnt_path, HFSIOC_RESIZE_VOLUME, &new_bytes, 0) != 0) {
            warn("HFS resize failed on %s; rolling back GPT", mnt_path);
            if (device_open(&dev, gpt_device_path, true, false)) {
                if (!write_virtual_gpt(&dev, &gpt))
                    warnx("failed to roll back GPT");
                device_close(&dev);
            }
            return EXIT_FAILURE;
        }
    }
    rc = EXIT_SUCCESS;

out:
    device_close(&dev);
    return rc;
}

static const struct {
    const char *name;
    int (*run)(int argc, char **argv);
    const char *help;
} commands[] = {
    {"help", cmd_help, nullptr},
    {"info", cmd_info,
     "  info [-debug]\n"
     "      Print information about the LwVM configuration.\n"
     "      With -debug, print more information, even if the device\n"
     "      appears to be invalid or corrupt.\n"},
    {"check", cmd_check,
     "  check\n"
     "      Perform integrity checks on the device.\n"},
    {"init", cmd_init,
     "  init\n"
     "      Initialise the device for use by LwVM.\n"
     "      WARNING: this command may cause data loss.\n"},
    {"repair", cmd_repair,
     "  repair [-force]\n"
     "      Repair the device back to a functional state.\n"
     "      Without -force, repairs that may cause major data loss are disabled\n"
     "      and the repair operation may fail to return the device to a usable state.\n"
     "      WARNING: this command may cause data loss, even without the -force\n"
     "      option.\n"},
    {"upgrade", cmd_upgrade,
     "  upgrade\n"
     "      Upgrades the LwVM structures to the most recent version, if applicable.\n"},
    {"adjust", cmd_adjust,
     "  adjust [-force] <partition> <size>\n"
     "      Adjusts the size of <partition> to <size> blocks.\n"
     "      Existing partitions will be moved to keep the exported layout compact.\n"
     "      With -force, allow relocating other mounted partitions.\n"
     "      To add a partition, specify a partition number one greater than\n"
     "      the current partition count. To delete a partition, set its size\n"
     "      to zero.\n"
     "      If <partition> hosts a currently-mounted HFS filesystem, the filesystem\n"
     "      will be resized to suit.\n"},
};

static void usage(FILE *out)
{
    auto *prog = getprogname();
    fprintf(out,
            "usage: %s <command> [arg ...]\n"
            "       %s -v\n"
            "       %s -h | --help\n\n"
            "commands:\n",
            prog, prog, prog);
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (commands[i].help)
            fputs(commands[i].help, out);
    }
}

int main(int argc, char **argv)
{
    const struct option longopts[] = {
        {"help", no_argument, nullptr, 'h'},
        {},
    };

    for (int ch; (ch = getopt_long(argc, argv, "+hv", longopts, nullptr)) != -1;) {
        switch (ch) {
        case 'v':
            fputs(version_string, stdout);
            return EXIT_SUCCESS;
        case 'h':
            usage(stdout);
            return EXIT_SUCCESS;
        default:
            usage(stderr);
            return EXIT_FAILURE;
        }
    }

    argc -= optind;
    argv += optind;

    if (argc < 1) {
        usage(stderr);
        return EXIT_FAILURE;
    }

    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (strcmp(commands[i].name, argv[0]) == 0) {
            int rc = commands[i].run(argc - 1, argv + 1);
            if (rc < 0) {
                usage(stderr);
                return EXIT_FAILURE;
            }
            return rc;
        }
    }

    warnx("unknown command: %s", argv[0]);
    usage(stderr);
    return EXIT_FAILURE;
}
