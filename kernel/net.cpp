/* 1.1 network: two card drivers (virtio-net, Intel 82540EM) plus IPv4 / ARP /
 * UDP / TCP, enough to run DHCP, a DNS A lookup and one HTTP GET.
 *
 * Everything is polled (no interrupts, no timers): each wait is a bounded
 * spin, so a guest without a NIC fails once, quickly, and `apj` falls back
 * to the on-disk mirror in /repo.
 *
 * Adding a third card means writing three functions (init/send/recv) and one
 * branch in nic_send()/nic_recv(); the protocol code below never looks at
 * hardware.
 */
#include "net.hpp"
#include "pci.hpp"
#include "hw.hpp"
#include "kstd.hpp"

namespace nova {

Net net;

namespace {

/* ======================= driver layer ================================= */

enum : uint8_t { kNicNone = 0, kNicVirtio = 1, kNicE1000 = 2 };
uint8_t g_nic = kNicNone;

uint8_t g_our_mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
uint8_t g_gw_mac[6] = {0, 0, 0, 0, 0, 0};
uint32_t g_our_ip = 0;
uint32_t g_gateway = 0;
uint32_t g_netmask = 0;

constexpr uint32_t kBroadcast = 0xFFFFFFFFu;

alignas(16) uint8_t g_frame[2048];          /* rx_poll() hands frames out here */
alignas(16) uint8_t g_out[1600];            /* build buffer for transmissions */
uint8_t g_raw[24576];                       /* the whole HTTP response */
uint8_t g_udp[1024];                        /* one UDP payload */

/* ---- virtio-net (legacy PCI I/O bar) ---- */

constexpr uint16_t kVHostFeatures = 0x00;
constexpr uint16_t kVGuestFeatures = 0x04;
constexpr uint16_t kVQueuePfn = 0x08;
constexpr uint16_t kVQueueSize = 0x0C;
constexpr uint16_t kVQueueSelect = 0x0E;
constexpr uint16_t kVQueueNotify = 0x10;
constexpr uint16_t kVStatus = 0x12;
constexpr uint16_t kVConfig = 0x14;         /* virtio_net_config: mac[6] */

constexpr uint8_t kVxAck = 0x01;
constexpr uint8_t kVxDriver = 0x02;
constexpr uint8_t kVxDriverOk = 0x04;
constexpr uint8_t kVxFailed = 0x80;

constexpr uint16_t kVDescWrite = 0x0002;

constexpr int kRxBufs = 16;
constexpr int kRxBufBytes = 2048;

alignas(4096) uint8_t g_rxq[12288];
alignas(4096) uint8_t g_txq[12288];
alignas(16) uint8_t g_rxbuf[kRxBufs][kRxBufBytes];
alignas(16) uint8_t g_txbuf[2048];

struct Desc { uint64_t addr; uint32_t len; uint16_t flags; uint16_t next; };

uint16_t g_io = 0;
uint16_t g_rx_qsz = 0;
uint16_t g_tx_qsz = 0;
uint16_t g_rx_used_seen = 0;
uint16_t g_tx_used_seen = 0;

uint16_t* rx_avail_idx() { return reinterpret_cast<uint16_t*>(g_rxq + 16 * 256 + 2); }
uint16_t* rx_avail_ring() { return reinterpret_cast<uint16_t*>(g_rxq + 16 * 256 + 4); }
uint16_t* rx_used_idx() { return reinterpret_cast<uint16_t*>(g_rxq + 8192 + 2); }
uint32_t* rx_used_ring() { return reinterpret_cast<uint32_t*>(g_rxq + 8192 + 4); }
uint16_t* tx_avail_idx() { return reinterpret_cast<uint16_t*>(g_txq + 16 * 256 + 2); }
uint16_t* tx_avail_ring() { return reinterpret_cast<uint16_t*>(g_txq + 16 * 256 + 4); }
uint16_t* tx_used_idx() { return reinterpret_cast<uint16_t*>(g_txq + 8192 + 2); }

inline void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
inline void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
inline uint16_t get16(const uint8_t* p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
inline uint32_t get32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3]; }

void vpost_rx(uint16_t id) {
    Desc* d = reinterpret_cast<Desc*>(g_rxq);
    d[id].addr = (uint64_t)(uintptr_t)g_rxbuf[id];
    d[id].len = kRxBufBytes;
    d[id].flags = kVDescWrite;
    d[id].next = 0;
    uint16_t* idx = rx_avail_idx();
    rx_avail_ring()[*idx % (g_rx_qsz ? g_rx_qsz : 256)] = id;
    __asm__ volatile("mfence" ::: "memory");
    *idx = (uint16_t)(*idx + 1);
}

bool virtio_send(const uint8_t* frame, uint32_t len) {
    if (!g_io) return false;
    Desc* d = reinterpret_cast<Desc*>(g_txq);
    if (len > sizeof(g_txbuf) - 12) return false;
    /* virtio-net puts a virtio_net_hdr in front of every frame, TX included.
     * Legacy devices (what we negotiate here) use the 10-byte form. */
    kstd::fill_bytes(g_txbuf, 0, 10);
    kstd::copy_bytes(g_txbuf + 10, frame, len);
    d[0].addr = (uint64_t)(uintptr_t)g_txbuf;
    d[0].len = len + 10;
    d[0].flags = 0;
    d[0].next = 0;
    uint16_t* idx = tx_avail_idx();
    tx_avail_ring()[*idx % (g_tx_qsz ? g_tx_qsz : 256)] = 0;
    __asm__ volatile("mfence" ::: "memory");
    *idx = (uint16_t)(*idx + 1);
    hw::outw(g_io + kVQueueNotify, 1);

    for (uint32_t spin = 0; spin < 60000; ++spin) {
        __asm__ volatile("pause");
        if (*tx_used_idx() != g_tx_used_seen) {
            g_tx_used_seen = *tx_used_idx();
            return true;
        }
    }
    return false;
}

int virtio_recv() {
    if (!g_io) return 0;
    uint16_t used = *rx_used_idx();
    if (used == g_rx_used_seen) {
        /* Legacy devices only look at the avail ring when kicked. */
        static uint32_t idle_kicks = 0;
        if ((++idle_kicks & 63) == 0) hw::outw(g_io + kVQueueNotify, 0);
        return 0;
    }
    /* used elem is two 32-bit words: {id, len} */
    uint32_t* elem = &rx_used_ring()[2 * (g_rx_used_seen % (g_rx_qsz ? g_rx_qsz : 256))];
    uint16_t id = (uint16_t)(elem[0] & 0xFFFF);
    uint32_t bytes = elem[1];
    g_rx_used_seen = (uint16_t)(g_rx_used_seen + 1);
    int n = 0;
    if (id < kRxBufs) {
        const uint8_t* b = g_rxbuf[id];
        /* The legacy virtio header is 10 bytes; a transitional device that
         * thinks it negotiated VERSION_1 writes 12.  Whichever lands on a
         * sane ethertype wins, so the exact negotiation does not matter. */
        int hdr = 10;
        uint16_t et10 = get16(b + 10 + 12);
        uint16_t et12 = get16(b + 12 + 12);
        if ((et10 != 0x0800 && et10 != 0x0806) && (et12 == 0x0800 || et12 == 0x0806)) hdr = 12;
        n = (int)bytes - hdr;
        if (n > (int)sizeof(g_frame)) n = (int)sizeof(g_frame);
        if (n > 0) kstd::copy_bytes(g_frame, b + hdr, (size_t)n);
        else n = 0;
    }
    vpost_rx(id);
    return n;
}

bool virtio_init(const PciDev& d) {
    if (!(d.bar[0] & 1)) return false;
    g_io = (uint16_t)(d.bar[0] & 0xFFFC);
    pci_enable_io_mem(d.bus, d.dev, d.fn);

    hw::outb(g_io + kVStatus, 0);
    hw::outb(g_io + kVStatus, kVxAck | kVxDriver);
    hw::outl(g_io + kVGuestFeatures, 1u << 5);       /* VIRTIO_NET_F_MAC only */

    /* MAC from the device config (offset 0x14 in the legacy I/O bar) */
    for (int i = 0; i < 6; ++i) g_our_mac[i] = (uint8_t)hw::inb(g_io + kVConfig + i);

    for (uint32_t i = 0; i < sizeof(g_rxq); ++i) g_rxq[i] = 0;
    for (uint32_t i = 0; i < sizeof(g_txq); ++i) g_txq[i] = 0;

    hw::outw(g_io + kVQueueSelect, 0);
    g_rx_qsz = hw::inw(g_io + kVQueueSize);
    if (g_rx_qsz < kRxBufs || g_rx_qsz > 256) return false;
    hw::outl(g_io + kVQueuePfn, (uint32_t)(uintptr_t)g_rxq >> 12);

    hw::outw(g_io + kVQueueSelect, 1);
    g_tx_qsz = hw::inw(g_io + kVQueueSize);
    if (g_tx_qsz < 2 || g_tx_qsz > 256) return false;
    hw::outl(g_io + kVQueuePfn, (uint32_t)(uintptr_t)g_txq >> 12);

    g_rx_used_seen = 0;
    g_tx_used_seen = 0;
    for (uint16_t i = 0; i < kRxBufs; ++i) vpost_rx(i);
    hw::outw(g_io + kVQueueNotify, 0);

    hw::outb(g_io + kVStatus, kVxAck | kVxDriver | kVxDriverOk);
    if (hw::inb(g_io + kVStatus) & kVxFailed) return false;
    (void)hw::inb(g_io + kVStatus + 1);   /* ack ISR */
    /* keep the rx queue as the selected one, then kick it */
    hw::outw(g_io + kVQueueSelect, 0);
    hw::outl(g_io + kVQueuePfn, (uint32_t)(uintptr_t)g_rxq >> 12);
    hw::outw(g_io + kVQueueSelect, 1);
    hw::outl(g_io + kVQueuePfn, (uint32_t)(uintptr_t)g_txq >> 12);
    hw::outw(g_io + kVQueueNotify, 0);
    return true;
}

/* ---- Intel 82540EM (e1000) ---- */

constexpr uint16_t kE1000Ctrl = 0x0000;
constexpr uint16_t kE1000Status = 0x0008;
constexpr uint16_t kE1000Imc = 0x00D8;
constexpr uint16_t kE1000Rctl = 0x0100;
constexpr uint16_t kE1000Tipg = 0x0410;
constexpr uint16_t kE1000Tctl = 0x0400;
constexpr uint16_t kE1000Rdbal = 0x2800;
constexpr uint16_t kE1000Rdbah = 0x2804;
constexpr uint16_t kE1000Rdlen = 0x2808;
constexpr uint16_t kE1000Rdh = 0x2810;
constexpr uint16_t kE1000Rdt = 0x2818;
constexpr uint16_t kE1000Tdbal = 0x3800;
constexpr uint16_t kE1000Tdbah = 0x3804;
constexpr uint16_t kE1000Tdlen = 0x3808;
constexpr uint16_t kE1000Tdh = 0x3810;
constexpr uint16_t kE1000Tdt = 0x3818;
constexpr uint16_t kE1000Ral0 = 0x5400;
constexpr uint16_t kE1000Rah0 = 0x5404;

struct E1000Tx { uint64_t addr; uint16_t len; uint8_t cso; uint8_t cmd; uint8_t status; uint8_t css; uint16_t special; } __attribute__((packed));
struct E1000Rx { uint64_t addr; uint16_t len; uint16_t csum; uint8_t status; uint8_t errors; uint16_t special; } __attribute__((packed));

constexpr int kE1RxN = 16;
constexpr int kE1TxN = 8;

alignas(16) E1000Rx g_e1rx[kE1RxN];
alignas(16) E1000Tx g_e1tx[kE1TxN];
alignas(16) uint8_t g_e1rxb[kE1RxN][2048];
alignas(16) uint8_t g_e1txb[2048];

uint32_t g_mmio = 0;
int g_e1_rx_tail = 0;
int g_e1_tx_cur = 0;

volatile uint32_t* e1_reg(uint16_t off) {
    return reinterpret_cast<volatile uint32_t*>((uintptr_t)g_mmio + off);
}
inline uint32_t e1_r32(uint16_t off) { return *e1_reg(off); }
inline void e1_w32(uint16_t off, uint32_t v) { *e1_reg(off) = v; }

bool e1000_init(const PciDev& d) {
    if ((d.bar[0] & 1) || d.bar[0] == 0) return false;      /* need memory space */
    g_mmio = d.bar[0] & 0xFFFFFFF0u;
    pci_enable_io_mem(d.bus, d.dev, d.fn);

    e1_w32(kE1000Ctrl, e1_r32(kE1000Ctrl) | (1u << 26));     /* CTRL.RST */
    for (int i = 0; i < 200000; ++i) {
        if (!(e1_r32(kE1000Ctrl) & (1u << 26))) break;
        __asm__ volatile("pause");
    }
    e1_w32(kE1000Imc, 0xFFFFFFFFu);                          /* no interrupts */
    for (int i = 0; i < 128; ++i) e1_w32((uint16_t)(0x5200 + i * 4), 0);

    uint32_t ral = e1_r32(kE1000Ral0);
    uint32_t rah = e1_r32(kE1000Rah0);
    g_our_mac[0] = (uint8_t)(ral);
    g_our_mac[1] = (uint8_t)(ral >> 8);
    g_our_mac[2] = (uint8_t)(ral >> 16);
    g_our_mac[3] = (uint8_t)(ral >> 24);
    g_our_mac[4] = (uint8_t)(rah);
    g_our_mac[5] = (uint8_t)(rah >> 8);
    bool zero = true;
    for (int i = 0; i < 6; ++i) if (g_our_mac[i]) zero = false;
    if (zero) {
        const uint8_t fallback[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
        for (int i = 0; i < 6; ++i) g_our_mac[i] = fallback[i];
    }
    uint32_t nral = (uint32_t)g_our_mac[0] | ((uint32_t)g_our_mac[1] << 8) |
                    ((uint32_t)g_our_mac[2] << 16) | ((uint32_t)g_our_mac[3] << 24);
    uint32_t nrah = (uint32_t)g_our_mac[4] | ((uint32_t)g_our_mac[5] << 8) | 0x80000000u;
    e1_w32(kE1000Ral0, nral);
    e1_w32(kE1000Rah0, nrah);

    for (int i = 0; i < kE1RxN; ++i) {
        g_e1rx[i].addr = (uint64_t)(uintptr_t)g_e1rxb[i];
        g_e1rx[i].len = 0;
        g_e1rx[i].status = 0;
    }
    for (int i = 0; i < kE1TxN; ++i) {
        g_e1tx[i].addr = 0;
        g_e1tx[i].len = 0;
        g_e1tx[i].status = 1;      /* DD: free */
        g_e1tx[i].cmd = 0;
    }
    g_e1_rx_tail = 0;
    g_e1_tx_cur = 0;

    e1_w32(kE1000Rdbal, (uint32_t)(uintptr_t)g_e1rx);
    e1_w32(kE1000Rdbah, 0);
    e1_w32(kE1000Rdlen, (uint32_t)(kE1RxN * sizeof(E1000Rx)));
    e1_w32(kE1000Rdh, 0);
    e1_w32(kE1000Rdt, (uint32_t)(kE1RxN - 1));
    /* EN | BAM (broadcast) | SECRC (strip CRC), 2048-byte buffers */
    e1_w32(kE1000Rctl, (1u << 1) | (1u << 15) | (1u << 26));

    e1_w32(kE1000Tdbal, (uint32_t)(uintptr_t)g_e1tx);
    e1_w32(kE1000Tdbah, 0);
    e1_w32(kE1000Tdlen, (uint32_t)(kE1TxN * sizeof(E1000Tx)));
    e1_w32(kE1000Tdh, 0);
    e1_w32(kE1000Tdt, 0);
    e1_w32(kE1000Tipg, 0x0060200Au);
    e1_w32(kE1000Tctl, 0x0004010Au);   /* EN | PSP | CT=0x10 | COLD */

    /* link status, bounded: a card with no link still counts as "up" */
    for (int i = 0; i < 100000; ++i) {
        if (e1_r32(kE1000Status) & 0x02) break;
        __asm__ volatile("pause");
    }
    return true;
}

bool e1000_send(const uint8_t* frame, uint32_t len) {
    if (!g_mmio || len > 1514) return false;
    kstd::copy_bytes(g_e1txb, frame, len);
    E1000Tx* d = &g_e1tx[g_e1_tx_cur];
    d->addr = (uint64_t)(uintptr_t)g_e1txb;
    d->len = (uint16_t)len;
    d->cso = 0;
    d->cmd = 0x0B;      /* EOP | IFCS | RS */
    d->status = 0;
    d->css = 0;
    d->special = 0;
    __asm__ volatile("mfence" ::: "memory");
    e1_w32(kE1000Tdt, (uint32_t)((g_e1_tx_cur + 1) % kE1TxN));

    for (int i = 0; i < 200000; ++i) {
        if (d->status & 0x01) break;
        __asm__ volatile("pause");
    }
    bool ok = (d->status & 0x01) != 0;
    g_e1_tx_cur = (g_e1_tx_cur + 1) % kE1TxN;
    return ok;
}

int e1000_recv() {
    if (!g_mmio) return 0;
    E1000Rx* d = &g_e1rx[g_e1_rx_tail];
    if (!(d->status & 0x01)) return 0;          /* DD */
    int n = (int)d->len;
    if (n > (int)sizeof(g_frame)) n = (int)sizeof(g_frame);
    if (n >= 14) kstd::copy_bytes(g_frame, g_e1rxb[g_e1_rx_tail], (size_t)n);
    else n = 0;
    d->status = 0;
    g_e1_rx_tail = (g_e1_rx_tail + 1) % kE1RxN;
    e1_w32(kE1000Rdt, (uint32_t)((g_e1_rx_tail + kE1RxN - 1) % kE1RxN));
    return n;
}

/* ---- dispatch ---- */

bool send_frame(const uint8_t* frame, uint32_t len) {
    if (g_nic == kNicVirtio) return virtio_send(frame, len);
    if (g_nic == kNicE1000) return e1000_send(frame, len);
    return false;
}

int rx_poll() {
    int n = 0;
    if (g_nic == kNicVirtio) n = virtio_recv();
    else if (g_nic == kNicE1000) n = e1000_recv();
    /* Ethernet pads anything shorter than 60 bytes (and some cards hand us
     * the CRC as well).  A bare TCP ACK therefore arrives looking like a
     * 6-byte segment, which ruins the sequence bookkeeping - clip every IPv4
     * frame to the length its own header declares. */
    if (n >= 34 && get16(g_frame + 12) == 0x0800) {
        int iplen = get16(g_frame + 16);
        if (iplen >= 20 && 14 + iplen < n) n = 14 + iplen;
    }
    return n;
}

uint16_t net_checksum(const uint8_t* data, uint32_t len) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i + 1 < len; i += 2)
        sum += ((uint32_t)data[i] << 8) | data[i + 1];
    if (len & 1) sum += (uint32_t)data[len - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum;
}

/* --- ethernet / ARP ---------------------------------------------------- */

bool arp_learn(uint32_t ip, uint8_t* out_mac, uint32_t budget) {
    uint8_t f[64];
    kstd::fill_bytes(f, 0, sizeof(f));
    for (int i = 0; i < 6; ++i) f[i] = 0xFF;
    kstd::copy_bytes(f + 6, g_our_mac, 6);
    put16(f + 12, 0x0806);
    put16(f + 14, 0x0001);
    put16(f + 16, 0x0800);
    f[18] = 6; f[19] = 4;
    put16(f + 20, 0x0001);
    kstd::copy_bytes(f + 22, g_our_mac, 6);
    put32(f + 28, g_our_ip);
    put32(f + 38, ip);
    send_frame(f, 42);

    for (uint32_t spin = 0; spin < budget; ++spin) {
        __asm__ volatile("pause");
        int n = rx_poll();
        if (n < 42 || get16(g_frame + 12) != 0x0806) continue;
        if (get16(g_frame + 20) != 0x0002) continue;
        if (get32(g_frame + 28) != ip) continue;
        kstd::copy_bytes(out_mac, g_frame + 22, 6);
        return true;
    }
    return false;
}

/* Next hop MAC for `ip`: broadcast for 255.255.255.255, the peer inside our
 * subnet, the gateway for anything else. */
bool route_mac(uint32_t ip, uint8_t* mac) {
    if (ip == kBroadcast) {
        for (int i = 0; i < 6; ++i) mac[i] = 0xFF;
        return true;
    }
    if (g_gateway && (ip & g_netmask) != (g_our_ip & g_netmask))
        return arp_learn(g_gateway, mac, 400000);
    return arp_learn(ip, mac, 400000);
}

/* --- IP / UDP ---------------------------------------------------------- */

void ip_output_from(uint32_t src, const uint8_t* dmac, uint32_t dst, uint8_t proto,
                    const uint8_t* payload, uint32_t plen) {
    kstd::copy_bytes(g_out, dmac, 6);
    kstd::copy_bytes(g_out + 6, g_our_mac, 6);
    put16(g_out + 12, 0x0800);
    uint8_t* ip = g_out + 14;
    kstd::fill_bytes(ip, 0, 20);
    ip[0] = 0x45;
    put16(ip + 2, (uint16_t)(20 + plen));
    put16(ip + 4, 0);
    put16(ip + 6, 0x4000);
    ip[8] = 64;
    ip[9] = proto;
    put32(ip + 12, src);
    put32(ip + 16, dst);
    put16(ip + 10, net_checksum(ip, 20));
    kstd::copy_bytes(ip + 20, payload, plen);
    send_frame(g_out, 14 + 20 + plen);
}

void ip_output(uint32_t dst, uint8_t proto, const uint8_t* payload, uint32_t plen) {
    ip_output_from(g_our_ip, g_gw_mac, dst, proto, payload, plen);
}

/* UDP checksum is left at 0 (legal for IPv4) so the DHCP/DNS paths stay
 * small; the pseudo-header arithmetic is not worth the bytes here. */
void udp_output(uint32_t src, const uint8_t* dmac, uint32_t dst, uint16_t sport,
                uint16_t dport, const uint8_t* data, uint32_t len) {
    alignas(16) static uint8_t seg[1200];
    if (len > 1100) len = 1100;
    put16(seg + 0, sport);
    put16(seg + 2, dport);
    put16(seg + 4, (uint16_t)(8 + len));
    put16(seg + 6, 0);
    if (len) kstd::copy_bytes(seg + 8, data, len);
    ip_output_from(src, dmac, dst, 17, seg, 8 + len);
}

/* Waits for a UDP datagram to `dport`; payload lands in g_udp. */
int udp_wait(uint16_t dport, uint32_t budget, uint32_t* from_ip, uint16_t* from_port) {
    for (uint32_t spin = 0; spin < budget; ++spin) {
        __asm__ volatile("pause");
        int n = rx_poll();
        if (n < 42) continue;
        if (get16(g_frame + 12) != 0x0800) continue;
        int ihl = (int)(g_frame[14] & 0x0F) * 4;
        if (ihl < 20 || n < 14 + ihl + 8) continue;
        if (g_frame[23] != 17) continue;
        const uint8_t* u = g_frame + 14 + ihl;
        int ulen = get16(u + 4);
        if (ulen < 8) continue;
        if (get16(u + 2) != dport) continue;
        int plen = ulen - 8;
        if (plen > (int)sizeof(g_udp)) plen = (int)sizeof(g_udp);
        if (plen > 0) kstd::copy_bytes(g_udp, u + 8, (size_t)plen);
        if (from_ip) *from_ip = get32(g_frame + 26);
        if (from_port) *from_port = get16(u);
        return plen;
    }
    return 0;
}

/* --- TCP --------------------------------------------------------------- */

uint16_t tcp_checksum(uint32_t src, uint32_t dst, const uint8_t* seg, uint32_t len) {
    uint8_t pseudo[12];
    put32(pseudo + 0, src);
    put32(pseudo + 4, dst);
    pseudo[8] = 0;
    pseudo[9] = 6;
    put16(pseudo + 10, (uint16_t)len);
    uint32_t sum = 0;
    for (int i = 0; i < 12; i += 2) sum += get16(pseudo + i);
    for (uint32_t i = 0; i + 1 < len; i += 2) sum += get16(seg + i);
    if (len & 1) sum += (uint32_t)seg[len - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum;
}

uint32_t g_dst_ip = 0;
uint16_t g_dst_port = 0;
uint32_t g_snd_seq = 0;
uint32_t g_rcv_nxt = 0;
uint16_t g_sport = 40000;

void tcp_send(uint32_t dst, uint16_t dport, uint16_t sport, uint32_t seq,
              uint32_t ack, uint8_t flags, const uint8_t* data, uint32_t dlen) {
    alignas(16) static uint8_t seg[1500];
    put16(seg + 0, sport);
    put16(seg + 2, dport);
    put32(seg + 4, seq);
    put32(seg + 8, ack);
    seg[12] = 0x50;
    seg[13] = flags;
    put16(seg + 14, 4096);
    put16(seg + 16, 0);
    seg[17] = 0; seg[18] = 0; seg[19] = 0;
    if (dlen) kstd::copy_bytes(seg + 20, data, dlen);
    put16(seg + 16, tcp_checksum(g_our_ip, dst, seg, 20 + dlen));
    ip_output(dst, 6, seg, 20 + dlen);
}

/* Waits for a segment from the mirror; returns its TCP flags (0 = timeout). */
uint8_t tcp_next(uint32_t budget, uint32_t* seen_seq) {
    for (uint32_t spin = 0; spin < budget; ++spin) {
        __asm__ volatile("pause");
        int n = rx_poll();
        if (!n) continue;
        if (get16(g_frame + 12) == 0x0806) {
            if (get16(g_frame + 20) == 0x0001 && get32(g_frame + 28) == g_gateway)
                kstd::copy_bytes(g_gw_mac, g_frame + 22, 6);
            continue;
        }
        if (get16(g_frame + 12) != 0x0800 || g_frame[23] != 6) continue;
        if (get32(g_frame + 26) != g_dst_ip) continue;
        const uint8_t* t = g_frame + 34;
        int tlen = n - 34;
        if (tlen < 20) continue;
        if (get16(t + 0) != g_dst_port || get16(t + 2) != g_sport) continue;
        if (seen_seq) *seen_seq = get32(t + 4);
        return t[13];
    }
    return 0;
}

/* Header block starts at raw[0] and ends at `hend`.  Returns the body length
 * the server promised, or -1 when it did not say (connection close). */
int parse_content_length(const uint8_t* raw, int hend) {
    int i = 0;
    while (i < hend) {
        int eol = i;
        while (eol < hend && raw[eol] != '\n') ++eol;
        const char* line = (const char*)raw + i;
        if (eol - i > 15 && line[0] != ' ' && line[0] != '\t') {
            char head[20];
            int k = 0;
            for (; k < 19 && i + k < eol; ++k) head[k] = line[k];
            head[k] = 0;
            for (char* p = head; *p; ++p)
                if (*p >= 'A' && *p <= 'Z') *p = (char)(*p + 32);
            if (kstd::starts_with(head, "content-length:")) {
                const char* v = line + 15;
                while (*v == ' ' || *v == '\t') ++v;
                return (int)kstd::parse_u32(v);
            }
        }
        i = eol + 1;
    }
    return -1;
}

/* One HTTP/1.0 exchange; body lands in `out`. Returns body length or -1. */
bool g_keep_raw = false;

int http_exchange(uint8_t* out, int max, const char* request) {
    uint32_t isn = g_snd_seq;
    g_snd_seq = isn + 1;
    g_rcv_nxt = 0;

    bool syn_ack = false;
    uint32_t peer_seq = 0;
    for (int attempt = 0; attempt < 6 && !syn_ack; ++attempt) {
        tcp_send(g_dst_ip, g_dst_port, g_sport, isn, 0, 0x02, nullptr, 0);
        uint8_t f = tcp_next(500000, &peer_seq);
        if ((f & 0x12) == 0x12) syn_ack = true;
    }
    if (!syn_ack) return -1200;

    g_rcv_nxt = peer_seq + 1;
    tcp_send(g_dst_ip, g_dst_port, g_sport, isn + 1, g_rcv_nxt, 0x10, nullptr, 0);

    int len = (int)kstd::strlen(request);
    int sent = 0;
    while (sent < len) {
        int chunk = len - sent;
        if (chunk > 1200) chunk = 1200;
        tcp_send(g_dst_ip, g_dst_port, g_sport, g_snd_seq, g_rcv_nxt, 0x18,
                 (const uint8_t*)request + sent, (uint32_t)chunk);
        g_snd_seq += (uint32_t)chunk;
        sent += chunk;
    }

    int raw_len = 0;
    int idle = 0;
    bool fin = false;
    int want = -1;                       /* promised body size, once known */
    while (raw_len < (int)sizeof(g_raw) && !fin) {
        int n = rx_poll();
        if (!n) {
            __asm__ volatile("pause");
            if (++idle > 600000) break;
            continue;
        }
        idle = 0;
        if (get16(g_frame + 12) != 0x0800 || g_frame[23] != 6) continue;
        if (get32(g_frame + 26) != g_dst_ip) continue;
        const uint8_t* t = g_frame + 34;
        int tlen = n - 34;
        if (tlen < 20) continue;
        if (get16(t + 0) != g_dst_port || get16(t + 2) != g_sport) continue;
        int hlen = (int)(t[12] >> 4) * 4;
        int dlen = tlen - hlen;
        uint8_t fl = t[13];
        uint32_t seq = get32(t + 4);

        if (dlen > 0 && seq == g_rcv_nxt) {
            int c = dlen;
            if (raw_len + c > (int)sizeof(g_raw)) c = (int)sizeof(g_raw) - raw_len;
            if (c > 0) {
                kstd::copy_bytes(g_raw + raw_len, t + hlen, (size_t)c);
                raw_len += c;
            }
            g_rcv_nxt += (uint32_t)dlen;
            tcp_send(g_dst_ip, g_dst_port, g_sport, g_snd_seq, g_rcv_nxt, 0x10, nullptr, 0);

            if (want < 0) {
                int hend = -1;
                for (int i = 0; i + 3 < raw_len; ++i)
                    if (g_raw[i] == '\r' && g_raw[i + 1] == '\n' && g_raw[i + 2] == '\r' &&
                        g_raw[i + 3] == '\n') { hend = i + 4; break; }
                if (hend > 0) {
                    if (!g_keep_raw && !(g_raw[9] == '2')) return -1202;
                    want = parse_content_length(g_raw, hend);
                    if (want < 0) want = -2;            /* read until FIN */
                }
            }
            if (want >= 0) {
                int hend = -1;
                for (int i = 0; i + 3 < raw_len; ++i)
                    if (g_raw[i] == '\r' && g_raw[i + 1] == '\n' && g_raw[i + 2] == '\r' &&
                        g_raw[i + 3] == '\n') { hend = i + 4; break; }
                if (hend > 0 && raw_len - hend >= want) break;
            }
        } else if (dlen > 0) {
            /* duplicate or out of order: re-ack what we already hold */
            tcp_send(g_dst_ip, g_dst_port, g_sport, g_snd_seq, g_rcv_nxt, 0x10, nullptr, 0);
        }
        if (fl & 0x01) {
            g_rcv_nxt += 1;
            tcp_send(g_dst_ip, g_dst_port, g_sport, g_snd_seq, g_rcv_nxt, 0x11, nullptr, 0);
            fin = true;
        }
    }

    int hend = -1;
    for (int i = 0; i + 3 < raw_len; ++i)
        if (g_raw[i] == '\r' && g_raw[i + 1] == '\n' && g_raw[i + 2] == '\r' &&
            g_raw[i + 3] == '\n') { hend = i + 4; break; }
    if (hend < 0) return -1201;
    /* -I wants the status line and headers, so hand back the whole response */
    if (g_keep_raw) {
        int n = raw_len;
        if (n > max) n = max;
        if (n > 0) kstd::copy_bytes(out, g_raw, (size_t)n);
        out[n] = 0;
        return n;
    }
    if (!(g_raw[9] == '2')) return -1202;

    int blen = raw_len - hend;
    if (blen > max) blen = max;
    if (blen > 0) kstd::copy_bytes(out, g_raw + hend, (size_t)blen);
    out[blen] = 0;
    return blen;
}

/* --- DHCP -------------------------------------------------------------- */

struct DhcpLease {
    uint32_t ip = 0, mask = 0, gw = 0, dns = 0, server = 0, secs = 0;
};

uint32_t g_dhcp_xid = 0x4E4F5601u;

int dhcp_build(uint8_t* p, uint8_t msgtype, uint32_t req_ip, uint32_t server,
               uint32_t xid) {
    kstd::fill_bytes(p, 0, 300);
    p[0] = 1;                 /* BOOTREQUEST */
    p[1] = 1;                 /* ethernet */
    p[2] = 6;                 /* hlen */
    put32(p + 4, xid);
    put16(p + 8, 0);
    put16(p + 10, 0x8000);    /* broadcast flag */
    kstd::copy_bytes(p + 28, g_our_mac, 6);
    put32(p + 236, 0x63825363u);   /* magic cookie */

    int o = 240;
    p[o++] = 53; p[o++] = 1; p[o++] = msgtype;
    if (msgtype == 3) {            /* DHCPREQUEST: requested IP + server id */
        p[o++] = 50; p[o++] = 4; put32(p + o, req_ip); o += 4;
        p[o++] = 54; p[o++] = 4; put32(p + o, server); o += 4;
    }
    p[o++] = 55; p[o++] = 6;       /* parameter request list */
    p[o++] = 1; p[o++] = 3; p[o++] = 6; p[o++] = 15; p[o++] = 28; p[o++] = 42;
    p[o++] = 12; p[o++] = 4; p[o++] = 'n'; p[o++] = 'o'; p[o++] = 'v'; p[o++] = 'a';
    p[o++] = 255;
    return o > 300 ? o : 300;      /* BOOTP wants a 300-byte minimum */
}

bool dhcp_parse(const uint8_t* b, int blen, uint8_t want, DhcpLease* out) {
    if (blen < 240 || b[0] != 2) return false;     /* BOOTREPLY */
    if (get32(b + 236) != 0x63825363u) return false;
    uint32_t mask = 0, gw = 0, dns = 0, server = 0, secs = 0;
    uint8_t mtype = 0;
    int i = 240;
    while (i < blen) {
        uint8_t c = b[i++];
        if (c == 255) break;
        if (c == 0) continue;
        if (i >= blen) break;
        uint8_t l = b[i++];
        if (i + l > blen) break;
        const uint8_t* v = b + i;
        if (c == 53 && l >= 1) mtype = v[0];
        else if (c == 1 && l >= 4) mask = get32(v);
        else if (c == 3 && l >= 4) gw = get32(v);
        else if (c == 6 && l >= 4) dns = get32(v);
        else if (c == 54 && l >= 4) server = get32(v);
        else if (c == 51 && l >= 4) secs = get32(v);
        i += l;
    }
    if (mtype != want) return false;
    out->ip = get32(b + 16);
    out->mask = mask ? mask : 0xFFFFFF00u;
    out->gw = gw;
    out->dns = dns;
    out->server = server;
    out->secs = secs;
    return true;
}

/* Sends a DISCOVER/REQUEST and waits for the matching reply. */
uint8_t dhcp_send_wait(uint8_t msgtype, uint8_t want, uint32_t req_ip,
                       uint32_t server, DhcpLease* out) {
    uint8_t pkt[320];
    int len = dhcp_build(pkt, msgtype, req_ip, server, g_dhcp_xid);
    uint8_t bc[6];
    for (int i = 0; i < 6; ++i) bc[i] = 0xFF;
    /* TCG makes a "short" spin quite short, and slirp answers in its own
     * time, so a lease is retried as a whole: fire, listen, fire again. */
    for (int round = 0; round < 3; ++round) {
        udp_output(0, bc, kBroadcast, 68, 67, pkt, (uint32_t)len);
        for (int listen = 0; listen < 2; ++listen) {
            uint32_t from = 0;
            uint16_t fromport = 0;
            int n = udp_wait(68, 1500000, &from, &fromport);
            if (n > 0 && fromport == 67 && dhcp_parse(g_udp, n, want, out)) return 1;
        }
    }
    return 0;
}

/* --- DNS --------------------------------------------------------------- */

uint16_t g_dns_sport = 41000;
uint16_t g_dns_id = 0x4E4F;

int dns_build_query(uint8_t* q, const char* host) {
    int i = 12;
    const char* p = host;
    while (*p) {
        const char* dot = p;
        int l = 0;
        while (*dot && *dot != '.') { ++dot; ++l; }
        if (l == 0 || l > 63) return 0;
        q[i++] = (uint8_t)l;
        for (int k = 0; k < l; ++k) q[i++] = (uint8_t)p[k];
        if (!*dot) break;
        p = dot + 1;
    }
    q[i++] = 0;
    put16(q + i, 1); i += 2;      /* QTYPE A */
    put16(q + i, 1); i += 2;      /* QCLASS IN */
    put16(q + 0, ++g_dns_id);
    put16(q + 2, 0x0100);         /* recursion desired */
    put16(q + 4, 1);              /* QDCOUNT */
    put16(q + 6, 0);
    put16(q + 8, 0);
    put16(q + 10, 0);
    return i;
}

/* Walks the answer section looking for the first A record. */
bool dns_parse(const uint8_t* r, int n, uint16_t want_id, uint32_t* out) {
    if (n < 12) return false;
    if (get16(r + 0) != want_id) return false;
    if ((r[3] & 0x0F) != 0) return false;      /* RCODE != NOERROR */
    int qd = get16(r + 4), an = get16(r + 6);
    int p = 12;
    for (int q = 0; q < qd; ++q) {
        while (p < n) {
            uint8_t c = r[p];
            if (c == 0) { ++p; break; }
            if ((c & 0xC0) == 0xC0) { p += 2; break; }
            p += c + 1;
        }
        p += 4;
    }
    for (int a = 0; a < an; ++a) {
        if (p + 12 > n) return false;
        if ((r[p] & 0xC0) == 0xC0) p += 2;
        else {
            while (p < n && r[p]) p += r[p] + 1;
            ++p;
        }
        if (p + 10 > n) return false;
        uint16_t type = get16(r + p);
        uint16_t rdlen = get16(r + p + 8);
        p += 10;
        if (p + rdlen > n) return false;
        if (type == 1 && rdlen == 4) { *out = get32(r + p); return true; }
        p += rdlen;    /* skip CNAME and friends */
    }
    return false;
}

}  // namespace

/* ======================= Net: public surface =========================== */

void Net::ip_str(uint32_t ip, char* out, int len) {
    if (len < 16) { if (len > 0) out[0] = 0; return; }
    int k = 0;
    for (int s = 24; s >= 0; s -= 8) {
        int v = (int)((ip >> s) & 0xFF);
        char t[4];
        int tlen = 0;
        if (v == 0) { t[tlen++] = '0'; }
        while (v > 0) { t[tlen++] = (char)('0' + v % 10); v /= 10; }
        while (tlen > 0 && k < len - 1) out[k++] = t[--tlen];
        if (s > 0 && k < len - 1) out[k++] = '.';
    }
    out[k] = 0;
}

bool Net::parse_ipv4(const char* s, uint32_t* out) {
    uint32_t parts[4];
    const char* p = s;
    for (int i = 0; i < 4; ++i) {
        if (*p < '0' || *p > '9') return false;
        uint32_t v = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9' && digits < 3) { v = v * 10 + (uint32_t)(*p++ - '0'); ++digits; }
        if (v > 255) return false;
        parts[i] = v;
        if (i < 3) {
            if (*p != '.') return false;
            ++p;
        }
    }
    if (*p != 0) return false;
    *out = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
    return true;
}

bool Net::parse_url(const char* url, uint32_t* ip, uint16_t* port, const char** path) {
    if (!kstd::starts_with(url, "http://")) return false;
    const char* p = url + 7;
    char host[80];
    int h = 0;
    while (*p && *p != '/' && *p != ':' && h < 79) host[h++] = *p++;
    host[h] = 0;
    uint16_t prt = 80;
    if (*p == ':') { ++p; prt = (uint16_t)kstd::parse_u32(p); while (*p >= '0' && *p <= '9') ++p; }
    if (!parse_ipv4(host, ip)) return false;
    *port = prt;
    *path = (*p == '/') ? p : "/";
    return true;
}

bool Net::probe() {
    if (ready_) return true;
    PciDev d;
    if (!pci_find_class(0x020000, &d)) {
        kstd::copy(status_, "no ethernet controller", sizeof(status_));
        return false;
    }
    bool ok = false;
    if (d.vendor == 0x1AF4 && (d.device == 0x1000 || d.device == 0x1041)) {
        kstd::copy(drv_, "virtio-net", sizeof(drv_));
        ok = virtio_init(d);
        g_nic = ok ? kNicVirtio : kNicNone;
        if (!ok) kstd::copy(status_, "virtio-net refused to start", sizeof(status_));
    } else if (d.vendor == 0x8086 && (d.device == 0x100E || d.device == 0x100F || d.device == 0x1004)) {
        kstd::copy(drv_, d.device == 0x100E ? "e1000" : "e1000 (8254x)", sizeof(drv_));
        ok = e1000_init(d);
        g_nic = ok ? kNicE1000 : kNicNone;
        if (!ok) kstd::copy(status_, "e1000 has no memory BAR", sizeof(status_));
    } else {
        char b[8];
        char msg[56];
        kstd::copy(msg, "unsupported NIC ", sizeof(msg));
        kstd::append_str(msg, kstd::hex_byte_buf((uint8_t)(d.vendor >> 8), b), sizeof(msg));
        kstd::append_str(msg, kstd::hex_byte_buf((uint8_t)d.vendor, b), sizeof(msg));
        kstd::append_str(msg, ":", sizeof(msg));
        kstd::append_str(msg, kstd::hex_byte_buf((uint8_t)(d.device >> 8), b), sizeof(msg));
        kstd::append_str(msg, kstd::hex_byte_buf((uint8_t)d.device, b), sizeof(msg));
        kstd::copy(status_, msg, sizeof(status_));
        return false;
    }
    if (!ok) return false;

    char b[3];
    mac_[0] = 0;
    for (int i = 0; i < 6; ++i) {
        kstd::append_str(mac_, kstd::hex_byte_buf(g_our_mac[i], b), sizeof(mac_));
        if (i != 5) kstd::append_str(mac_, ":", sizeof(mac_));
    }
    g_our_ip = 0;
    g_gateway = 0;
    g_netmask = 0;
    for (int i = 0; i < 6; ++i) g_gw_mac[i] = 0;
    kstd::copy(status_, "card up, no address", sizeof(status_));
    ready_ = true;
    return true;
}

bool Net::dhcp(char* err, int errlen) {
    if (!ready_ && !probe()) {
        kstd::copy(err, status_, (size_t)errlen);
        return false;
    }
    g_dhcp_xid = 0x4E4F5600u | ((g_dhcp_xid + 0x11u) & 0xFFu);
    DhcpLease offer;
    if (!dhcp_send_wait(1, 2, 0, 0, &offer)) {
        kstd::copy(err, "DHCP: no OFFER (is a server reachable?)", (size_t)errlen);
        return false;
    }
    DhcpLease ack;
    if (!dhcp_send_wait(3, 5, offer.ip, offer.server, &ack)) {
        kstd::copy(err, "DHCP: OFFER came but no ACK", (size_t)errlen);
        return false;
    }
    ip_ = ack.ip ? ack.ip : offer.ip;
    mask_ = ack.mask;
    gw_ = ack.gw ? ack.gw : offer.gw;
    dns_ = ack.dns ? ack.dns : offer.dns;
    if (!gw_) gw_ = ack.server;
    lease_ = ack.secs;

    g_our_ip = ip_;
    g_gateway = gw_;
    g_netmask = mask_;
    for (int i = 0; i < 6; ++i) g_gw_mac[i] = 0;
    configured_ = true;
    kstd::copy(cfg_src_, "dhcp", sizeof(cfg_src_));
    kstd::copy(status_, "up", sizeof(status_));
    return true;
}

bool Net::use_static(uint32_t ip, uint32_t mask, uint32_t gw, uint32_t dns,
                     char* err, int errlen) {
    if (!ready_ && !probe()) {
        kstd::copy(err, status_, (size_t)errlen);
        return false;
    }
    if (!ip || !mask) {
        kstd::copy(err, "net static needs an address and a mask", (size_t)errlen);
        return false;
    }
    ip_ = ip;
    mask_ = mask;
    gw_ = gw;
    dns_ = dns ? dns : gw;
    lease_ = 0;
    g_our_ip = ip_;
    g_gateway = gw_;
    g_netmask = mask_;
    for (int i = 0; i < 6; ++i) g_gw_mac[i] = 0;
    configured_ = true;
    kstd::copy(cfg_src_, "static", sizeof(cfg_src_));
    kstd::copy(status_, "up", sizeof(status_));
    return true;
}

void Net::down() {
    configured_ = false;
    ip_ = gw_ = mask_ = dns_ = lease_ = 0;
    g_our_ip = 0;
    g_gateway = 0;
    g_netmask = 0;
    for (int i = 0; i < 6; ++i) g_gw_mac[i] = 0;
    kstd::copy(cfg_src_, "-", sizeof(cfg_src_));
    if (ready_) kstd::copy(status_, "card up, no address", sizeof(status_));
}

bool Net::resolve(const char* host, uint32_t* out_ip) {
    if (parse_ipv4(host, out_ip)) return true;
    if (!configured_) {
        char e[48];
        if (!dhcp(e, sizeof(e))) return false;
    }
    uint32_t srv = dns_ ? dns_ : gw_;
    if (!srv) return false;
    uint8_t mac[6];
    if (!route_mac(srv, mac)) return false;

    uint8_t q[300];
    int qlen = dns_build_query(q, host);
    if (!qlen) return false;
    uint16_t id = get16(q + 0);
    g_dns_sport = (uint16_t)(41000 + ((g_dns_sport + 7) % 2000));
    udp_output(g_our_ip, mac, srv, g_dns_sport, 53, q, (uint32_t)qlen);

    for (int round = 0; round < 2; ++round) {
        uint32_t from = 0;
        uint16_t fromport = 0;
        int n = udp_wait(g_dns_sport, 400000, &from, &fromport);
        if (n > 0 && fromport == 53 && from == srv) {
            if (dns_parse(g_udp, n, id, out_ip)) return true;
        }
        if (n == 0) udp_output(g_our_ip, mac, srv, g_dns_sport, 53, q, (uint32_t)qlen);
    }
    return false;
}

int Net::fetch(const char* url, uint8_t* out, int max, char* err, int errlen, bool raw) {
    if (!ready_ && !probe()) {
        kstd::copy(err, "no usable network card", (size_t)errlen);
        return -1;
    }
    if (!configured_) {
        char e[48];
        if (!dhcp(e, sizeof(e))) {
            kstd::copy(err, e, (size_t)errlen);
            return -1;
        }
    }

    if (!kstd::starts_with(url, "http://")) {
        kstd::copy(err, "apj can only fetch plain http://", (size_t)errlen);
        return -1;
    }
    const char* p = url + 7;
    char host[80];
    int h = 0;
    while (*p && *p != '/' && *p != ':' && h < 79) host[h++] = *p++;
    host[h] = 0;
    if (!h) { kstd::copy(err, "url has no host", (size_t)errlen); return -1; }
    uint16_t port = 80;
    if (*p == ':') { ++p; port = (uint16_t)kstd::parse_u32(p); while (*p >= '0' && *p <= '9') ++p; }
    const char* path = (*p == '/') ? p : "/";

    uint32_t ip = 0;
    bool literal = parse_ipv4(host, &ip);
    if (!literal && !resolve(host, &ip)) {
        kstd::copy(err, "DNS lookup failed", (size_t)errlen);
        return -1;
    }

    uint8_t dmac[6];
    if (!route_mac(ip, dmac)) {
        kstd::copy(err, "no ARP reply for the next hop", (size_t)errlen);
        return -1;
    }
    kstd::copy_bytes(g_gw_mac, dmac, 6);

    g_dst_ip = ip;
    g_dst_port = port;
    g_sport = (uint16_t)(40000 + (g_snd_seq & 0x3FF));
    g_snd_seq += 0x1234;

    char req[400];
    kstd::copy(req, "GET ", sizeof(req));
    kstd::append_str(req, path, sizeof(req));
    kstd::append_str(req, " HTTP/1.0\r\nHost: ", sizeof(req));
    kstd::append_str(req, host, sizeof(req));
    kstd::append_str(req, "\r\nUser-Agent: apj-1.1\r\nConnection: close\r\n\r\n", sizeof(req));

    /* A single lossy exchange is not worth reporting: QEMU's slirp under TCG
     * drops the odd segment, so a failed GET is retried on a fresh port. */
    g_keep_raw = raw;
    int rc = http_exchange(out, max, req);
    for (int retry = 0; retry < 2 && rc < 0; ++retry) {
        g_sport = (uint16_t)(40000 + ((g_sport + 137) & 0x3FF));
        g_snd_seq += 0x777;
        rc = http_exchange(out, max, req);
    }
    g_keep_raw = false;
    if (rc < 0) {
        if (rc == -1202) kstd::copy(err, "server answered with a non-200 status", (size_t)errlen);
        else if (rc == -1200) kstd::copy(err, "server did not answer the SYN", (size_t)errlen);
        else kstd::copy(err, "http exchange failed", (size_t)errlen);
        return -1;
    }
    return rc;
}

int Net::http_get(const char* url, uint8_t* out, int max, char* err, int errlen) {
    return fetch(url, out, max, err, errlen, false);
}

/* Same request, but the whole response (status line + headers + body) comes
 * back untouched so `curl -I` can print it. */
int Net::http_head(const char* url, uint8_t* out, int max, char* err, int errlen) {
    return fetch(url, out, max, err, errlen, true);
}

void Net::diagnose(char* out, int len) {
    if (!ready_ && !probe()) { if (out) kstd::copy(out, status_, (size_t)len); return; }
    uint8_t f[64];
    kstd::fill_bytes(f, 0, sizeof(f));
    for (int i = 0; i < 6; ++i) f[i] = 0xFF;
    kstd::copy_bytes(f + 6, g_our_mac, 6);
    put16(f + 12, 0x0806);
    put16(f + 14, 0x0001);
    put16(f + 16, 0x0800);
    f[18] = 6; f[19] = 4;
    put16(f + 20, 0x0001);
    kstd::copy_bytes(f + 22, g_our_mac, 6);
    put32(f + 28, g_our_ip);
    put32(f + 38, g_gateway);
    bool tx = send_frame(f, 42);

    int frames = 0, arps = 0;
    for (uint32_t spin = 0; spin < 400000; ++spin) {
        __asm__ volatile("pause");
        int n = rx_poll();
        if (!n) continue;
        ++frames;
        if (get16(g_frame + 12) == 0x0806) ++arps;
    }
    char num[12];
    auto fmt = [&](int v) {
        if (v == 0) { num[0] = '0'; num[1] = 0; return; }
        char t[12];
        int n2 = 0;
        while (v > 0 && n2 < 11) { t[n2++] = (char)('0' + v % 10); v /= 10; }
        int k = 0;
        while (n2 > 0) num[k++] = t[--n2];
        num[k] = 0;
    };
    kstd::copy(out, "tx ", (size_t)len);
    kstd::append_str(out, tx ? "ok" : "TIMEOUT", (size_t)len);
    kstd::append_str(out, ", frames ", (size_t)len);
    fmt(frames);
    kstd::append_str(out, num, (size_t)len);
    kstd::append_str(out, ", arp replies ", (size_t)len);
    fmt(arps);
    kstd::append_str(out, num, (size_t)len);
    kstd::append_str(out, ", driver ", (size_t)len);
    kstd::append_str(out, drv_, (size_t)len);
}

}  // namespace nova
