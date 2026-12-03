// rtsa_dma_bench - standalone check that the PL is producing valid spectrum
// frames, without starting the Qt application.
//
// It opens /dev/rtsa_dma, arms the ring, drains frames and validates every V1
// header.  One run answers three questions:
//   1. is the PL emitting bytes at all, and at what rate?
//   2. are those bytes a well-formed V1 frame (magic / length / bin count)?
//   3. what does the spectrum look like (peak bin, level, floor)?
//
// Raw frames can be dumped for offline analysis with tools/rtsa_frame_tool.
//
// Build (cross):
//   aarch64-linux-gnu-gcc -O2 -static -Wall -Wextra -o dma_benchmark dma_benchmark.c -lm
// Build (on target):
//   gcc -O2 -static -Wall -Wextra -o dma_benchmark dma_benchmark.c -lm
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <inttypes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#include "rtsa_dma_uapi.h"

#define FRAME_MAGIC             0x52545341u
#define FRAME_VERSION_V1        1u
#define FRAME_VERSION_V2        2u
#define FRAME_HEADER_BYTES_V1   64u
#define FRAME_HEADER_BYTES_V2   80u
#define DEFAULT_FRAME_BYTES     2128u

static volatile sig_atomic_t g_running = 1;

static void on_signal(int signo)
{
    (void)signo;
    g_running = 0;
}

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
        | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

struct frame_header {
    uint32_t magic;
    uint16_t version;
    uint16_t header_bytes;
    uint32_t frame_bytes;
    uint32_t flags;
    uint64_t sequence;
    int64_t center_hz;
    uint64_t span_hz;
    uint32_t bin_count;
    uint8_t trace_mode;
    uint8_t window_type;
    uint8_t data_format;
    uint8_t unit;
    uint16_t epoch;
    int32_t cal_q16;
    bool has_v2;
    uint32_t fft_count;
    uint16_t overlap_percent;
    uint16_t peak_bin;
    uint32_t gap_count;
    int16_t peak_log_db001;
};

static bool parse_header(const uint8_t *buf, size_t bytes, struct frame_header *h)
{
    if (bytes < FRAME_HEADER_BYTES_V1) {
        return false;
    }
    memset(h, 0, sizeof(*h));
    h->magic        = rd32(buf + 0x00);
    h->version      = rd16(buf + 0x04);
    h->header_bytes = rd16(buf + 0x06);
    h->frame_bytes  = rd32(buf + 0x08);
    h->flags        = rd32(buf + 0x0C);
    h->sequence     = rd64(buf + 0x10);
    h->center_hz    = (int64_t)rd64(buf + 0x20);
    h->span_hz      = rd64(buf + 0x28);
    h->bin_count    = rd32(buf + 0x30);
    h->trace_mode   = buf[0x34];
    h->window_type  = buf[0x37];
    h->cal_q16      = (int32_t)rd32(buf + 0x38);
    h->data_format  = buf[0x3C];
    h->unit         = buf[0x3D];
    h->epoch        = rd16(buf + 0x3E);
    if (h->version == FRAME_VERSION_V2 && bytes >= FRAME_HEADER_BYTES_V2) {
        h->has_v2          = true;
        h->fft_count       = rd32(buf + 0x40);
        h->overlap_percent = rd16(buf + 0x44);
        h->peak_bin        = rd16(buf + 0x46);
        h->gap_count       = rd32(buf + 0x48);
        h->peak_log_db001  = (int16_t)rd16(buf + 0x4C);
    }
    return true;
}

// Same coherent-gain table and reference configuration as the application, so
// the dBFS values printed here match what the GUI shows.
static double window_cg(uint8_t type)
{
    switch (type) {
    case 0: return 1.000000;
    case 1: return 0.500000;
    case 2: return 0.540000;
    case 3: return 0.420000;
    case 4: return 0.358402;
    case 5: return 0.215579;
    default: return 1.000000;
    }
}

static double normalization_db(uint32_t bins, uint8_t window)
{
    if (bins == 0) {
        return 0.0;
    }
    const double ref = 1024.0 * 0.358402;
    const double cur = (double)bins * window_cg(window);
    return -20.0 * log10(cur / ref);
}

static double frame_offset_db(const struct frame_header *h)
{
    return (double)h->cal_q16 / 65536.0
        + normalization_db(h->bin_count, h->window_type);
}

struct spectrum_summary {
    int peak_bin;
    double peak_db;
    double floor_db;
    double peak_mhz;
};

static void analyse_bins(const int16_t *bins, const struct frame_header *h,
                         struct spectrum_summary *out)
{
    const double offset = frame_offset_db(h);
    double floor_db = 0.0;
    double peak_db = -1.0e9;
    int peak_bin = 0;

    for (uint32_t i = 0; i < h->bin_count; ++i) {
        const double db = (double)bins[i] * 0.01 + offset;
        if (db > peak_db) {
            peak_db = db;
            peak_bin = (int)i;
        }
        if (i == 0 || db < floor_db) {
            floor_db = db;
        }
    }

    // 帧头 fftShift 位（bit3）为 0 时 payload 是自然序（DC 在 bin 0），
    // 而下面的频率公式按"DC 居中"计算，所以要把索引折算到居中序。
    // 上位机同样会旋转（SpectrumFrameCodec::copyInt16LogBins），
    // 这样工具和界面报出的 bin 序号、频率才一致。
    int report_bin = peak_bin;
    if (h->bin_count > 1U && (h->flags & (1u << 3)) == 0U) {
        report_bin = (peak_bin + (int)(h->bin_count / 2U)) % (int)h->bin_count;
    }

    out->peak_bin = report_bin;
    out->peak_db = peak_db;
    out->floor_db = floor_db;
    if (h->bin_count > 0 && h->span_hz > 0) {
        const double start = (double)h->center_hz - (double)h->span_hz * 0.5;
        const double width = (double)h->span_hz / (double)h->bin_count;
        out->peak_mhz = (start + ((double)report_bin + 0.5) * width) / 1.0e6;
    } else {
        out->peak_mhz = 0.0;
    }
}

static void print_ascii_spectrum(const int16_t *bins, uint32_t count, double offset)
{
    const int rows = 12;
    const int cols = 64;
    double lo = 0.0;
    double hi = 0.0;

    for (uint32_t i = 0; i < count; ++i) {
        const double db = (double)bins[i] * 0.01 + offset;
        if (i == 0 || db < lo) lo = db;
        if (i == 0 || db > hi) hi = db;
    }
    if (hi - lo < 1.0) {
        hi = lo + 1.0;
    }
    for (int r = 0; r < rows; ++r) {
        const double limit = hi - (hi - lo) * (double)r / (double)(rows - 1);
        printf("  %7.1f |", limit);
        for (int c = 0; c < cols; ++c) {
            const uint32_t idx = (uint32_t)((uint64_t)c * count / (uint64_t)cols);
            const double db = (double)bins[idx] * 0.01 + offset;
            putchar(db >= limit ? '#' : ' ');
        }
        putchar('\n');
    }
}

// ---------------------------------------------------------------------------
// Optional PL-side diagnostics through the UIO register window.
// ---------------------------------------------------------------------------
static int find_uio(const char *name, char *path, size_t len)
{
    char npath[128];
    for (int i = 0; i < 32; ++i) {
        snprintf(npath, sizeof(npath), "/sys/class/uio/uio%d/name", i);
        FILE *f = fopen(npath, "r");
        if (!f) {
            continue;
        }
        char buf[64] = { 0 };
        const bool got = fgets(buf, sizeof(buf), f) != NULL;
        fclose(f);
        if (!got) {
            continue;
        }
        buf[strcspn(buf, "\n")] = '\0';
        if (strcmp(buf, name) == 0) {
            snprintf(path, len, "/dev/uio%d", i);
            return 0;
        }
    }
    return -1;
}

static volatile uint32_t *map_regs(const char *path)
{
    const int fd = open(path, O_RDWR | O_SYNC);
    if (fd < 0) {
        return NULL;
    }
    const long page = sysconf(_SC_PAGESIZE);
    void *p = mmap(NULL, (size_t)page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        return NULL;
    }
    return (volatile uint32_t *)p;
}

// Some PetaLinux images ship a uio_pdrv_genirq that never matches the
// "generic-uio" compatible string, so /sys/class/uio has no entry for the BRAM
// controller at all.  Fall back to mapping the PL window through /dev/mem.
static volatile uint32_t *map_regs_phys(uint64_t phys)
{
    const int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) {
        return NULL;
    }
    const long page = sysconf(_SC_PAGESIZE);
    void *p = mmap(NULL, (size_t)page, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                   (off_t)phys);
    close(fd);
    if (p == MAP_FAILED) {
        return NULL;
    }
    return (volatile uint32_t *)p;
}

// Substring variant: mainline uio_pdrv_genirq reports the device-tree node name
// (e.g. "axi_bram_ctrl") rather than the "uio-name" property.
static int find_uio_substr(const char *needle, char *path, size_t len)
{
    char npath[128];
    for (int i = 0; i < 32; ++i) {
        snprintf(npath, sizeof(npath), "/sys/class/uio/uio%d/name", i);
        FILE *f = fopen(npath, "r");
        if (!f) {
            continue;
        }
        char buf[64] = { 0 };
        const bool got = fgets(buf, sizeof(buf), f) != NULL;
        fclose(f);
        if (!got) {
            continue;
        }
        buf[strcspn(buf, "\n")] = '\0';
        if (strstr(buf, needle) != NULL) {
            snprintf(path, len, "/dev/uio%d", i);
            return 0;
        }
    }
    return -1;
}

struct pl_diag {
    uint32_t drops;
    uint32_t fft_count;
    bool overflow;
    bool mismatch;
};

static bool read_pl_diag(volatile uint32_t *regs, struct pl_diag *out)
{
    if (!regs) {
        return false;
    }
    out->drops = regs[0x138 / 4];
    const uint32_t status = regs[0x13C / 4];
    out->fft_count = regs[0x140 / 4];
    out->overflow = (status & 0x1u) != 0u;
    out->mismatch = (status & 0x2u) != 0u;
    return true;
}

static int parse_overlap_arg(const char *arg)
{
    if (strcmp(arg, "auto") == 0 || strcmp(arg, "AUTO") == 0) return 0;
    if (strcmp(arg, "0") == 0) return 1;
    if (strcmp(arg, "50") == 0) return 2;
    if (strcmp(arg, "75") == 0) return 3;
    return -1;
}

static bool apply_pl_mode_switch(int dma_fd,
                                 volatile uint32_t *regs,
                                 int fft_size_opt,
                                 int overlap_mode_opt,
                                 uint32_t target_frame_bytes,
                                 bool quiet)
{
    if (!regs) {
        fprintf(stderr, "PL registers unavailable: cannot apply -f/-o\n");
        return false;
    }

    // Temporarily arm DMA with max(target, 8272) so an in-flight 4096-pt frame
    // drains cleanly without triggering AXI DMA DMAIntErr during commit.
    uint32_t drain_bytes = target_frame_bytes > 8272u ? target_frame_bytes : 8272u;
    if (ioctl(dma_fd, RTSA_IOC_SET_FRAME_SIZE, &drain_bytes) < 0) {
        fprintf(stderr, "SET_FRAME_SIZE(%u) before PL switch: %s\n",
                drain_bytes, strerror(errno));
        return false;
    }
    if (ioctl(dma_fd, RTSA_IOC_START) < 0) {
        fprintf(stderr, "START before PL switch: %s\n", strerror(errno));
        return false;
    }

    if (overlap_mode_opt >= 0) {
        regs[0x24C / 4] = (uint32_t)overlap_mode_opt;
    }
    if (fft_size_opt > 0) {
        regs[0x250 / 4] = (fft_size_opt == 4096) ? 1u : 0u;
    }
    const uint16_t prev_epoch = (uint16_t)(regs[0x134 / 4] & 0xFFFFu);
    const uint16_t next_epoch = (uint16_t)(prev_epoch + 1u == 0u ? 1u : prev_epoch + 1u);
    regs[0x11C / 4] = next_epoch;
    (void)regs[0x11C / 4]; // barrier
    regs[0x120 / 4] = 0u;
    regs[0x120 / 4] = 1u;

    const uint64_t deadline_ns = now_ns() + 250000000ull;
    bool switched = false;
    while (now_ns() < deadline_ns) {
        struct rtsa_buffer_info info;
        while (ioctl(dma_fd, RTSA_IOC_DEQUEUE, &info) == 0) {
            ioctl(dma_fd, RTSA_IOC_QUEUE, &info.index);
        }
        const uint32_t busy = regs[0x130 / 4] & 0x1u;
        const uint16_t active = (uint16_t)(regs[0x134 / 4] & 0xFFFFu);
        if (busy == 0u && active == next_epoch) {
            switched = true;
            break;
        }
        usleep(1000);
    }

    struct rtsa_buffer_info drain_info;
    while (ioctl(dma_fd, RTSA_IOC_DEQUEUE, &drain_info) == 0) {
        ioctl(dma_fd, RTSA_IOC_QUEUE, &drain_info.index);
    }
    ioctl(dma_fd, RTSA_IOC_STOP);

    if (!quiet) {
        printf("PL mode switch  : fft=%s, overlap=%s, epoch=%u (%s)\n",
               fft_size_opt > 0 ? (fft_size_opt == 4096 ? "4096" : "1024") : "keep",
               overlap_mode_opt >= 0
                   ? (overlap_mode_opt == 0 ? "auto"
                      : overlap_mode_opt == 1 ? "0%"
                      : overlap_mode_opt == 2 ? "50%" : "75%")
                   : "keep",
               next_epoch,
               switched ? "applied" : "timeout");
    }
    return true;
}

static void usage(const char *prog)
{
    printf("usage: %s [options]\n"
           "  -n, --frames N     stop after N valid frames (0 = unlimited)\n"
           "  -t, --seconds S    stop after S seconds (default 5)\n"
           "  -s, --frame-size B expected frame bytes (default 2128; 8272 when -f 4096)\n"
           "  -f, --fft-size N   switch PL FFT size via 0x250: 1024 or 4096\n"
           "  -o, --overlap M    switch PL overlap mode via 0x24C: auto|0|50|75\n"
           "  -d, --dump FILE    write raw frames to FILE\n"
           "  -a, --ascii        print a coarse spectrum of the first valid frame\n"
           "  -q, --quiet        only print the final summary\n"
           "  -h, --help         this text\n"
           "exit: 0 = valid frames seen, 1 = none, 2 = device error\n",
           prog);
}

int main(int argc, char **argv)
{
    // 默认只受 -t 约束：-n 的兜底上限会让长跑测不到真实吞吐
    // （300 帧在 477 fps 下只有 0.6 秒，-t 10 实际被人为截断）。
    uint64_t want_frames = 0;
    double want_seconds = 5.0;
    uint32_t frame_bytes = DEFAULT_FRAME_BYTES;
    bool frame_size_explicit = false;
    int fft_size_opt = 0;
    int overlap_mode_opt = -1;
    const char *dump_path = NULL;
    bool ascii = false;
    bool quiet = false;

    static const struct option opts[] = {
        { "frames",     required_argument, NULL, 'n' },
        { "seconds",    required_argument, NULL, 't' },
        { "frame-size", required_argument, NULL, 's' },
        { "fft-size",   required_argument, NULL, 'f' },
        { "overlap",    required_argument, NULL, 'o' },
        { "dump",       required_argument, NULL, 'd' },
        { "ascii",      no_argument,       NULL, 'a' },
        { "quiet",      no_argument,       NULL, 'q' },
        { "help",       no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 }
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "n:t:s:f:o:d:aqh", opts, NULL)) != -1) {
        switch (opt) {
        case 'n': want_frames = strtoull(optarg, NULL, 0); break;
        case 't': want_seconds = strtod(optarg, NULL); break;
        case 's':
            frame_bytes = (uint32_t)strtoul(optarg, NULL, 0);
            frame_size_explicit = true;
            break;
        case 'f':
            fft_size_opt = (int)strtol(optarg, NULL, 0);
            if (fft_size_opt != 1024 && fft_size_opt != 4096) {
                fprintf(stderr, "invalid --fft-size '%s' (expected 1024 or 4096)\n", optarg);
                return 2;
            }
            break;
        case 'o':
            overlap_mode_opt = parse_overlap_arg(optarg);
            if (overlap_mode_opt < 0) {
                fprintf(stderr, "invalid --overlap '%s' (expected auto|0|50|75)\n", optarg);
                return 2;
            }
            break;
        case 'd': dump_path = optarg; break;
        case 'a': ascii = true; break;
        case 'q': quiet = true; break;
        case 'h': usage(argv[0]); return 0;
        default: usage(argv[0]); return 2;
        }
    }

    if (fft_size_opt > 0 && !frame_size_explicit) {
        frame_bytes = (fft_size_opt == 4096) ? 8272u : 2128u;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    const int fd = open("/dev/rtsa_dma", O_RDWR);
    if (fd < 0) {
        fprintf(stderr, "open /dev/rtsa_dma: %s\n", strerror(errno));
        return 2;
    }

    uint32_t uapi = 0;
    if (ioctl(fd, RTSA_IOC_GET_VERSION, &uapi) == 0) {
        if (!quiet) {
            printf("uapi version    : %u\n", uapi);
        }
        if (uapi != RTSA_UAPI_VERSION) {
            fprintf(stderr, "warning: driver UAPI %u, tool built for %u\n",
                    uapi, RTSA_UAPI_VERSION);
        }
    }

    char uio_path[64] = { 0 };
    const char *regs_source = NULL;
    volatile uint32_t *regs = NULL;
    struct pl_diag diag_start = { 0, 0, false, false };
    bool have_diag = false;
    if (find_uio("rtsa_regs", uio_path, sizeof(uio_path)) == 0) {
        regs = map_regs(uio_path);
        regs_source = uio_path;
    } else if (find_uio_substr("bram", uio_path, sizeof(uio_path)) == 0) {
        regs = map_regs(uio_path);
        regs_source = uio_path;
    } else {
        regs = map_regs_phys(0xA0000000ULL);
        regs_source = "/dev/mem @ 0xA0000000";
    }

    if (fft_size_opt > 0 || overlap_mode_opt >= 0) {
        if (!apply_pl_mode_switch(fd, regs, fft_size_opt, overlap_mode_opt,
                                  frame_bytes, quiet)) {
            close(fd);
            return 2;
        }
    }

    if (ioctl(fd, RTSA_IOC_SET_FRAME_SIZE, &frame_bytes) < 0) {
        fprintf(stderr, "SET_FRAME_SIZE(%u): %s (stop the app first)\n",
                frame_bytes, strerror(errno));
        close(fd);
        return 2;
    }

    const size_t map_bytes = (size_t)RTSA_RING_BUFFER_COUNT * RTSA_SLOT_SIZE;
    void *base = mmap(NULL, map_bytes, PROT_READ, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) {
        fprintf(stderr, "mmap(%zu): %s\n", map_bytes, strerror(errno));
        close(fd);
        return 2;
    }

    if (regs != NULL) {
        have_diag = read_pl_diag(regs, &diag_start);
    }

    if (!quiet) {
        printf("device          : /dev/rtsa_dma\n");
        printf("frame size      : %u B\n", frame_bytes);
        printf("ring            : %d slots x %d KiB\n",
               RTSA_RING_BUFFER_COUNT, RTSA_SLOT_SIZE / 1024);
        if (have_diag) {
            printf("PL registers    : %s (drops=%u, fft_count=%u, fifo_overflow=%s)\n",
                   regs_source, diag_start.drops, diag_start.fft_count,
                   diag_start.overflow ? "yes" : "no");
        } else {
            printf("PL registers    : not readable (no UIO entry, /dev/mem blocked)\n");
        }
    }

    if (ioctl(fd, RTSA_IOC_START) < 0) {
        fprintf(stderr, "START: %s\n", strerror(errno));
        munmap(base, map_bytes);
        close(fd);
        return 2;
    }

    FILE *dump = NULL;
    if (dump_path) {
        dump = fopen(dump_path, "wb");
        if (!dump) {
            fprintf(stderr, "open %s: %s\n", dump_path, strerror(errno));
        }
    }

    struct {
        uint64_t total;
        uint64_t valid;
        uint64_t bad_magic;
        uint64_t bad_header;
        uint64_t short_frame;
        uint64_t zero_filled;
        uint64_t no_power;
        uint64_t status_flags;
        uint64_t seq_gaps;
        uint64_t seq_dup;
        // Write-extent probe: compare each dequeued slot with the copy taken the
        // previous time that slot was dequeued.  A descriptor that completes
        // without the DMA writing anything leaves the slot byte-identical, and a
        // short transfer only changes a prefix.  This needs no driver support.
        uint64_t unchanged;
        uint64_t full_write;
        uint64_t partial_write;
        size_t   partial_min;
        size_t   partial_max;
    } st = { 0 };

    st.partial_min = (size_t)-1;

    // Shadow copy of every slot as it was on the previous dequeue.
    unsigned char *prev_buf = calloc((size_t)RTSA_RING_BUFFER_COUNT,
                                     (size_t)frame_bytes);
    unsigned char *prev_seen = calloc((size_t)RTSA_RING_BUFFER_COUNT, 1U);

    uint64_t first_seq = 0;
    uint64_t last_seq = 0;
    uint16_t last_epoch = 0;
    unsigned epoch_changes = 0;
    bool have_seq = false;
    bool have_frame = false;
    struct frame_header first_header = { 0 };
    struct spectrum_summary summary = { 0, 0.0, 0.0, 0.0 };
    int16_t *first_bins = NULL;
    uint32_t first_bin_count = 0;

    const uint64_t start_ns = now_ns();
    uint64_t next_report_ns = start_ns + 1000000000ull;
    uint64_t last_report_total = 0;

    while (g_running) {
        if ((double)(now_ns() - start_ns) / 1e9 >= want_seconds) {
            break;
        }
        if (want_frames != 0 && st.valid >= want_frames) {
            break;
        }

        struct pollfd pfd = { fd, POLLIN, 0 };
        const int pr = poll(&pfd, 1, 200);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (pr == 0 || !(pfd.revents & POLLIN)) {
            continue;
        }

        struct rtsa_buffer_info info;
        // Bound the drain: the driver can keep the completion queue non-empty
        // indefinitely, and without a cap this loop never returns to the
        // duration/frame checks above (it burns a core instead of stopping).
        int drained = 0;
        while (g_running && drained < 64
               && ioctl(fd, RTSA_IOC_DEQUEUE, &info) == 0) {
            ++drained;
            const uint8_t *slot = (const uint8_t *)base
                + (size_t)info.index * RTSA_SLOT_SIZE;
            const size_t available = info.size < RTSA_SLOT_SIZE
                ? (size_t)info.size : (size_t)RTSA_SLOT_SIZE;

            ++st.total;
            if (info.status != 0) {
                ++st.status_flags;
            }

            if (prev_buf != NULL && prev_seen != NULL
                && info.index < RTSA_RING_BUFFER_COUNT
                && available >= frame_bytes) {
                unsigned char *prev = prev_buf + (size_t)info.index * frame_bytes;
                if (prev_seen[info.index]) {
                    size_t first = 0;
                    while (first < frame_bytes && prev[first] == slot[first]) {
                        ++first;
                    }
                    if (first == frame_bytes) {
                        ++st.unchanged;
                    } else {
                        size_t last = frame_bytes;
                        while (last > first && prev[last - 1] == slot[last - 1]) {
                            --last;
                        }
                        if (last >= frame_bytes) {
                            ++st.full_write;
                        } else {
                            ++st.partial_write;
                            if (last < st.partial_min) st.partial_min = last;
                            if (last > st.partial_max) st.partial_max = last;
                        }
                    }
                }
                memcpy(prev, slot, frame_bytes);
                prev_seen[info.index] = 1U;
            }

            struct frame_header h;
            bool ok = false;
            if (!parse_header(slot, available, &h)) {
                ++st.short_frame;
            } else if (h.magic != FRAME_MAGIC) {
                ++st.bad_magic;
            } else if (!((h.version == FRAME_VERSION_V1 && h.header_bytes == FRAME_HEADER_BYTES_V1)
                         || (h.version == FRAME_VERSION_V2 && h.header_bytes == FRAME_HEADER_BYTES_V2))
                       || h.frame_bytes != (uint32_t)h.header_bytes + h.bin_count * 2u
                       || h.bin_count < 1024u || h.bin_count > 65536u
                       || (h.bin_count & (h.bin_count - 1u)) != 0u
                       || h.span_hz == 0u) {
                ++st.bad_header;
            } else if (available < h.frame_bytes) {
                ++st.short_frame;
            } else {
                ok = true;
            }

            if (ok) {
                // Constant patterns are the two failure modes seen on a board
                // that is not producing data: all-zero means the DMA never
                // wrote the slot, all 0x8000 means the log-magnitude stage saw
                // zero power.
                const int16_t *bins = (const int16_t *)(slot + h.header_bytes);
                bool all_zero = true;
                bool all_sentinel = true;
                for (uint32_t i = 0; i < h.bin_count; ++i) {
                    if (bins[i] != 0) all_zero = false;
                    if (bins[i] != (int16_t)-32768) all_sentinel = false;
                    if (!all_zero && !all_sentinel) break;
                }
                if (all_zero) {
                    ++st.zero_filled;
                    ok = false;
                } else if (all_sentinel) {
                    ++st.no_power;
                    ok = false;
                }
            }

            if (ok) {
                ++st.valid;
                if (!have_seq) {
                    first_seq = h.sequence;
                    last_epoch = h.epoch;
                    have_seq = true;
                } else {
                    if (h.sequence > last_seq + 1) {
                        st.seq_gaps += h.sequence - last_seq - 1;
                    } else if (h.sequence <= last_seq) {
                        ++st.seq_dup;
                    }
                    if (h.epoch != last_epoch) {
                        ++epoch_changes;
                        last_epoch = h.epoch;
                    }
                }
                last_seq = h.sequence;

                if (!have_frame) {
                    have_frame = true;
                    first_header = h;
                    analyse_bins((const int16_t *)(slot + h.header_bytes),
                                 &h, &summary);
                    if (ascii) {
                        first_bin_count = h.bin_count;
                        first_bins = (int16_t *)malloc((size_t)h.bin_count
                                                       * sizeof(int16_t));
                        if (first_bins) {
                            // 与 analyse_bins 保持同一口径：自然序时旋转成居中序，
                            // ASCII 图和界面上的形状才会一致。
                            const uint32_t n = h.bin_count;
                            const int16_t *src =
                                (const int16_t *)(slot + h.header_bytes);
                            if (n > 1U && (h.flags & (1u << 3)) == 0U) {
                                const uint32_t half = n / 2U;
                                memcpy(first_bins, src + half,
                                       (size_t)(n - half) * sizeof(int16_t));
                                memcpy(first_bins + (n - half), src,
                                       (size_t)half * sizeof(int16_t));
                            } else {
                                memcpy(first_bins, src,
                                       (size_t)n * sizeof(int16_t));
                            }
                        }
                    }
                }
            }

            // Dump every dequeued slot, valid or not, so offline analysis can
            // see where the byte stream lost frame alignment.
            if (dump) {
                // 16-byte record header so offline analysis can map each chunk
                // back to its slot index and completion status.
                uint32_t rec[4];
                rec[0] = info.index;
                rec[1] = (uint32_t)info.size;
                rec[2] = info.status;
                rec[3] = (uint32_t)info.sequence;
                fwrite(rec, 1, sizeof(rec), dump);
                fwrite(slot, 1, (size_t)info.size < RTSA_SLOT_SIZE
                                     ? (size_t)info.size
                                     : (size_t)RTSA_SLOT_SIZE,
                       dump);
            }

            if (ioctl(fd, RTSA_IOC_QUEUE, &info.index) < 0 && errno != EBUSY) {
                fprintf(stderr, "QUEUE(%u): %s\n", info.index, strerror(errno));
            }
        }

        if (!quiet && now_ns() >= next_report_ns) {
            const double elapsed = (double)(now_ns() - start_ns) / 1e9;
            const double fps = elapsed > 0.0
                ? (double)(st.total - last_report_total) / 1.0 : 0.0;
            printf("[%6.1fs] %7.1f fps  valid %" PRIu64 "  bad %" PRIu64
                   "  zero %" PRIu64 "\n",
                   elapsed, fps, st.valid,
                   st.bad_magic + st.bad_header + st.short_frame,
                   st.zero_filled + st.no_power);
            last_report_total = st.total;
            next_report_ns += 1000000000ull;
        }
    }

    if (dump) {
        fclose(dump);
    }

    struct pl_diag diag_end = { 0, 0, false, false };
    const bool have_end = read_pl_diag(regs, &diag_end);

    // 驱动侧统计：completed_frames 应和用户态出队数基本一致。
    // 两者差很多就说明"完成"是驱动报的，硬件并没有真的搬那么多帧。
    struct rtsa_stats drv_stats;
    const bool have_drv_stats = ioctl(fd, RTSA_IOC_GET_STATS, &drv_stats) == 0;

    ioctl(fd, RTSA_IOC_STOP);
    munmap(base, map_bytes);
    close(fd);
    free(prev_buf);
    free(prev_seen);

    const double elapsed_s = (double)(now_ns() - start_ns) / 1e9;
    const double fps = elapsed_s > 0.0 ? (double)st.valid / elapsed_s : 0.0;

    printf("\n--- summary ---\n");
    printf("frames          : %" PRIu64 " total, %" PRIu64 " valid, %" PRIu64
           " rejected\n", st.total, st.valid, st.total - st.valid);
    printf("  bad magic     : %" PRIu64 "\n", st.bad_magic);
    printf("  bad header    : %" PRIu64 "\n", st.bad_header);
    printf("  short frame   : %" PRIu64 "\n", st.short_frame);
    printf("  zero filled   : %" PRIu64 "\n", st.zero_filled);
    printf("  zero power    : %" PRIu64 "\n", st.no_power);
    printf("  status flags  : %" PRIu64 "\n", st.status_flags);
    if (st.unchanged + st.full_write + st.partial_write > 0U) {
        printf("write extent    : full %" PRIu64 ", partial %" PRIu64
               ", unchanged %" PRIu64 "\n",
               st.full_write, st.partial_write, st.unchanged);
        if (st.partial_write > 0U) {
            printf("  partial size  : min %zu B, max %zu B (frame is %u B)\n",
                   st.partial_min, st.partial_max, frame_bytes);
        }
        if (st.unchanged > 0U) {
            printf("  note          : 'unchanged' means the descriptor completed\n"
                   "                  without the DMA writing a single byte\n");
        }
    }
    printf("rate            : %.1f fps, %.2f MB/s\n",
           fps, fps * (double)frame_bytes / 1.0e6);
    if (have_drv_stats) {
        printf("driver          : completed %" PRIu64 ", overflow %" PRIu64
               ", short %" PRIu64 ", errors %" PRIu64 "\n",
               (uint64_t)drv_stats.completed_frames,
               (uint64_t)drv_stats.queue_overflows,
               (uint64_t)drv_stats.short_frames,
               (uint64_t)drv_stats.dma_errors);
    }

    if (have_seq) {
        printf("sequence        : %" PRIu64 " .. %" PRIu64
               ", gaps %" PRIu64 ", duplicates %" PRIu64 "\n",
               first_seq, last_seq, st.seq_gaps, st.seq_dup);
    }
    if (have_diag && have_end) {
        printf("PL drops        : +%u (total %u)\n",
               diag_end.drops - diag_start.drops, diag_end.drops);
        printf("PL fft_count    : +%u (total %u)\n",
               diag_end.fft_count - diag_start.fft_count, diag_end.fft_count);
        printf("PL fifo overflow: %s\n", diag_end.overflow ? "yes" : "no");
        printf("PL rfdc skew    : %s\n", diag_end.mismatch ? "yes" : "no");
    }
    if (have_frame) {
        printf("epoch           : %u (%u transitions)\n",
               last_epoch, epoch_changes);
        printf("header          : v%u (%u B hdr, %u B frame), %u bins, %" PRIu64 " Hz span, centre %" PRId64
               " Hz, window %u\n",
               first_header.version, first_header.header_bytes, first_header.frame_bytes,
               first_header.bin_count, first_header.span_hz,
               first_header.center_hz, first_header.window_type);
        if (first_header.has_v2) {
            printf("v2 realtime     : fft_count=%u, overlap=%u%%, gap_count=%u, hw_peak_bin=%u (%.2f dB raw)\n",
                   first_header.fft_count, first_header.overlap_percent,
                   first_header.gap_count, first_header.peak_bin,
                   (double)first_header.peak_log_db001 * 0.01);
        }
        printf("peak            : bin %d @ %.3f MHz, %.2f dBFS\n",
               summary.peak_bin, summary.peak_mhz, summary.peak_db);
        printf("floor           : %.2f dBFS\n", summary.floor_db);
    }

    if (ascii && first_bins) {
        printf("\nfirst frame spectrum:\n");
        print_ascii_spectrum(first_bins, first_bin_count,
                             frame_offset_db(&first_header));
    }
    free(first_bins);

    if (st.valid > 0) {
        printf("verdict         : PL DATA OK\n");
    } else {
        printf("verdict         : NO VALID FRAME\n");
        if (st.zero_filled > 0) {
            printf("hint            : slots are all zero -> the DMA is not writing; "
                   "check DMACR IRQ enable and the PL AXIS tvalid\n");
        } else if (st.bad_magic > 0) {
            printf("hint            : magic missing -> the PL is not emitting the "
                   "V1 header before the payload\n");
        } else if (st.total == 0) {
            printf("hint            : no completion at all -> check the IRQ path "
                   "and START on a stopped device\n");
        }
    }

    return st.valid > 0 ? 0 : 1;
}
