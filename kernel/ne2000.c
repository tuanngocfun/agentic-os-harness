#include "ne2000.h"
#include "io.h"

/* Pages 0x40..0x45 hold a transmit frame. The remaining 58 pages form
 * the receive ring. Page selectors and remote DMA share the command port. */
enum {
    BASE = 0x300, CR = 0, PSTART = 1, PSTOP = 2, BNRY = 3, TPSR = 4,
    TBCR0 = 5, TBCR1 = 6, ISR = 7, RSAR0 = 8, RSAR1 = 9, RBCR0 = 10,
    RBCR1 = 11, RCR = 12, TCR = 13, DCR = 14, IMR = 15, DATA = 16, RESET = 31,
    PAR = 1, CURR = 7, TX_PAGE = 0x40, RX_PAGE = 0x46, END_PAGE = 0x80,
    STOP = 1, START = 2, TX = 4, DMA_READ = 8, DMA_WRITE = 16,
    DMA_IDLE = 32, PAGE1 = 64, DMA_DONE = 64
};

static void reg_write(unsigned reg, uint8_t value) {
    io_out8(BASE + reg, value);
}

static uint8_t reg_read(unsigned reg) {
    return io_in8(BASE + reg);
}

static void dma_begin(unsigned addr, unsigned length, uint8_t direction) {
    length = (length + 1) & ~1u;
    reg_write(CR, START | DMA_IDLE);
    reg_write(ISR, DMA_DONE);
    reg_write(RBCR0, length);
    reg_write(RBCR1, length >> 8);
    reg_write(RSAR0, addr);
    reg_write(RSAR1, addr >> 8);
    reg_write(CR, START | direction);
}

static int dma_done(void) {
    for (int i = 0; i < 1024; i++) {
        if (reg_read(ISR) & DMA_DONE) {
            return 1;
        }
    }
    reg_write(CR, START | DMA_IDLE);
    return 0;
}

static int read_memory(unsigned addr, uint8_t *out, unsigned length) {
    dma_begin(addr, length, DMA_READ);
    for (unsigned i = 0; i < length; i += 2) {
        uint16_t word = io_in16(BASE + DATA);
        out[i] = word;
        if (i + 1 < length) {
            out[i + 1] = word >> 8;
        }
    }
    return dma_done();
}

int ne2000_init(uint8_t mac[6]) {
    if (reg_read(CR) == 0xff) {
        return 0;
    }
    reg_write(RESET, reg_read(RESET));
    reg_write(CR, STOP | DMA_IDLE);
    reg_write(IMR, 0);
    reg_write(DCR, 0x49);  /* 16-bit transfers, little endian */
    reg_write(RBCR0, 0);
    reg_write(RBCR1, 0);
    reg_write(RCR, 0x20);  /* monitor only during setup */
    reg_write(TCR, 2);
    uint8_t prom[32];
    if (!read_memory(0, prom, sizeof(prom)) || prom[28] != 0x57 ||
        prom[30] != 0x57 || (prom[0] & 1) || !prom[10] || prom[10] == 255) {
        return 0;
    }
    reg_write(CR, STOP | DMA_IDLE);
    reg_write(PSTART, RX_PAGE);
    reg_write(PSTOP, END_PAGE);
    reg_write(BNRY, END_PAGE - 1);
    reg_write(CR, STOP | DMA_IDLE | PAGE1);
    for (unsigned i = 0; i < 6; i++) {
        mac[i] = prom[2 * i];
        reg_write(PAR + i, mac[i]);
    }
    reg_write(CURR, RX_PAGE);
    reg_write(CR, START | DMA_IDLE);
    reg_write(ISR, 0xff);
    reg_write(TCR, 0);
    reg_write(RCR, 4);     /* local unicast and broadcast ARP */
    return 1;
}

int ne2000_send(const uint8_t *frame, unsigned length) {
    if (length > 1514 || (reg_read(CR) & TX)) {
        return 0;
    }
    unsigned padded = length < 60 ? 60 : length;
    dma_begin(TX_PAGE << 8, padded, DMA_WRITE);
    for (unsigned i = 0; i < padded; i += 2) {
        uint16_t word = i < length ? frame[i] : 0;
        if (i + 1 < length) {
            word |= (uint16_t)frame[i + 1] << 8;
        }
        io_out16(BASE + DATA, word);
    }
    if (!dma_done()) {
        return 0;
    }
    reg_write(TPSR, TX_PAGE);
    reg_write(TBCR0, padded);
    reg_write(TBCR1, padded >> 8);
    reg_write(ISR, 0x0a);
    reg_write(CR, START | DMA_IDLE | TX);
    return 1;
}

static void release_until(unsigned next) {
    reg_write(BNRY, next == RX_PAGE ? END_PAGE - 1 : next - 1);
    reg_write(ISR, 0x15);
}

int ne2000_receive(uint8_t *frame, unsigned capacity) {
    unsigned page = reg_read(BNRY) + 1;
    if (page == END_PAGE) {
        page = RX_PAGE;
    }
    reg_write(CR, START | DMA_IDLE | PAGE1);
    unsigned current = reg_read(CURR);
    reg_write(CR, START | DMA_IDLE);
    if (current == page || current < RX_PAGE || current >= END_PAGE) {
        return 0;
    }
    uint8_t header[4];
    if (page < RX_PAGE || page >= END_PAGE ||
        !read_memory(page << 8, header, sizeof(header)) ||
        header[1] < RX_PAGE || header[1] >= END_PAGE || header[1] == page) {
        release_until(current);
        return -1;
    }
    unsigned count = header[2] | ((unsigned)header[3] << 8);
    /* Count includes four bytes of FCS, absent from the frame we deliver.
     * Split a packet crossing PSTOP so no read enters the transmit area. */
    unsigned length = count - 4;
    unsigned start = (page << 8) + 4;
    unsigned first = (END_PAGE << 8) - start;
    if (first > length) {
        first = length;
    }
    int ok = (header[0] & 1) && count >= 18 && length <= capacity &&
             read_memory(start, frame, first) &&
             (length == first ||
              read_memory(RX_PAGE << 8, frame + first, length - first));
    release_until(header[1]);
    return ok ? (int)length : -1;
}
