/* 1.0 network: virtio-net + IPv4/ARP/TCP, just enough for one HTTP GET.
 *
 * Everything is polled (no interrupts, no timers): each wait is a bounded
 * spin, so a guest without a NIC fails once, quickly, and `apj` falls back
 * to the on-disk mirror in /repo.
 */
#include "net.hpp"
#include "pci.hpp"
#include "hw.hpp"
#include "kstd.hpp"

namespace nova {

Net net;

namespace {

constexpr uint16_t kHostFeatures = 0x00;
constexpr uint16_t kGuestFeatures = 0x04;
constexpr uint16_t kQueuePfn = 0x08;
constexpr uint16_t kQueueSize = 0x0C;
constexpr uint16_t kQueueSelect = 0x0E;
constexpr uint16_t kQueueNotify = 0x10;
constexpr uint16_t kStatus = 0x12;
constexpr uint16_t kConfig = 0x14;          /* virtio_net_config: mac[6] */

constexpr uint8_t kAck = 0x01;
constexpr uint8_t kDriver = 0x02;
constexpr uint8_t kDriverOk = 0x04;
constexpr uint8_t kFailed = 0x80;

constexpr uint16_t kDescWrite = 0x0002;
constexpr uint32_t kGateway = 0x0A000202;   /* 10.0.2.2 */
constexpr uint32_t kNetmask = 0xFFFFFF00;

constexpr int kRxBufs = 16;
constexpr int kRxBufBytes = 2048;

alignas(4096) uint8_t g_rxq[12288];
alignas(4096) uint8_t g_txq[12288];
alignas(16) uint8_t g_rxbuf[kRxBufs][kRxBufBytes];
alignas(16) uint8_t g_txbuf[2048];
alignas(16) uint8_t g_frame[2048];          /* rx_poll() hands frames out here */
alignas(16) uint8_t g_out[1600];            /* build buffer for transmissions */
uint8_t g_raw[24576];                       /* the whole HTTP response */

struct Desc { uint64_t addr; uint32_t len; uint16_t flags; uint16_t next; };

uint16_t g_io = 0;
uint16_t g_rx_qsz = 0;
uint16_t g_tx_qsz = 0;
uint16_t g_rx_used_seen = 0;
uint16_t g_tx_used_seen = 0;

uint8_t g_our_mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
uint8_t g_gw_mac[6] = {0x52, 0x55, 0x0A, 0x00, 0x02, 0x02};
uint32_t g_our_ip = 0x0A00020F;   /* 10.0.2.15 */
uint16_t g_sport = 40000;

uint32_t g_dst_ip = 0;
uint16_t g_dst_port = 0;
uint32_t g_snd_seq = 0;
uint32_t g_rcv_nxt = 0;

uint16_t net_checksum(const uint8_t* data, uint32_t len) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i + 1 < len; i += 2)
        sum += ((uint32_t)data[i] << 8) | data[i + 1];
    if (len & 1) sum += (uint32_t)data[len - 1] << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum;
}

/* Network headers are big-endian: these write wire order, not x86 order. */
inline void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
inline void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
inline uint16_t get16(const uint8_t* p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
inline uint32_t get32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3]; }

uint16_t* rx_avail_idx() { return reinterpret_cast<uint16_t*>(g_rxq + 16 * 256 + 2); }
uint16_t* rx_avail_ring() { return reinterpret_cast<uint16_t*>(g_rxq + 16 * 256 + 4); }
uint16_t* rx_used_idx() { return reinterpret_cast<uint16_t*>(g_rxq + 8192 + 2); }
uint32_t* rx_used_ring() { return reinterpret_cast<uint32_t*>(g_rxq + 8192 + 4); }
uint16_t* tx_avail_idx() { return reinterpret_cast<uint16_t*>(g_txq + 16 * 256 + 2); }
uint16_t* tx_avail_ring() { return reinterpret_cast<uint16_t*>(g_txq + 16 * 256 + 4); }
uint16_t* tx_used_idx() { return reinterpret_cast<uint16_t*>(g_txq + 8192 + 2); }

/* --- virtqueue plumbing ------------------------------------------------- */

void post_rx(uint16_t id) {
    Desc* d = reinterpret_cast<Desc*>(g_rxq);
    d[id].addr = (uint64_t)(uintptr_t)g_rxbuf[id];
    d[id].len = kRxBufBytes;
    d[id].flags = kDescWrite;
    d[id].next = 0;
    uint16_t* idx = rx_avail_idx();
    rx_avail_ring()[*idx % (g_rx_qsz ? g_rx_qsz : 256)] = id;
    __asm__ volatile("mfence" ::: "memory");
    *idx = (uint16_t)(*idx + 1);
}

bool send_frame(const uint8_t* frame, uint32_t len) {
    if (!g_io) return false;
    Desc* d = reinterpret_cast<Desc*>(g_txq);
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
    hw::outw(g_io + kQueueNotify, 1);

    for (uint32_t spin = 0; spin < 60000; ++spin) {
        __asm__ volatile("pause");
        if (*tx_used_idx() != g_tx_used_seen) {
            g_tx_used_seen = *tx_used_idx();
            return true;
        }
    }
    return false;
}

/* Pops one received frame into g_frame; returns its length (0 = nothing). */
int rx_poll() {
    if (!g_io) return 0;
    uint16_t used = *rx_used_idx();
    if (used == g_rx_used_seen) {
        /* Legacy devices only look at the avail ring when kicked. */
        static uint32_t idle_kicks = 0;
        if ((++idle_kicks & 63) == 0) hw::outw(g_io + kQueueNotify, 0);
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
    post_rx(id);
    return n;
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

/* --- IP / TCP ---------------------------------------------------------- */

void ip_output(uint32_t dst, uint8_t proto, const uint8_t* payload, uint32_t plen) {
    kstd::copy_bytes(g_out, g_gw_mac, 6);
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
    put32(ip + 12, g_our_ip);
    put32(ip + 16, dst);
    put16(ip + 10, net_checksum(ip, 20));
    kstd::copy_bytes(ip + 20, payload, plen);
    send_frame(g_out, 14 + 20 + plen);
}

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
            if (get16(g_frame + 20) == 0x0001 && get32(g_frame + 28) == kGateway)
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
int http_exchange(uint8_t* out, int max, const char* request) {
    uint32_t isn = g_snd_seq;
    g_snd_seq = isn + 1;
    g_rcv_nxt = 0;

    bool syn_ack = false;
    uint32_t peer_seq = 0;
    for (int attempt = 0; attempt < 4 && !syn_ack; ++attempt) {
        tcp_send(g_dst_ip, g_dst_port, g_sport, isn, 0, 0x02, nullptr, 0);
        uint8_t f = tcp_next(150000, &peer_seq);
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
            if (++idle > 200000) break;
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
                    if (!(g_raw[9] == '2')) return -1202;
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
    if (!(g_raw[9] == '2')) return -1202;

    int blen = raw_len - hend;
    if (blen > max) blen = max;
    if (blen > 0) kstd::copy_bytes(out, g_raw + hend, (size_t)blen);
    out[blen] = 0;
    return blen;
}

}  // namespace

bool Net::parse_url(const char* url, uint32_t* ip, uint16_t* port, const char** path) {
    if (!kstd::starts_with(url, "http://")) return false;
    const char* p = url + 7;
    uint32_t a, b, c, d;
    a = kstd::parse_u32(p); while (*p >= '0' && *p <= '9') ++p;
    if (*p != '.') return false; ++p;
    b = kstd::parse_u32(p); while (*p >= '0' && *p <= '9') ++p;
    if (*p != '.') return false; ++p;
    c = kstd::parse_u32(p); while (*p >= '0' && *p <= '9') ++p;
    if (*p != '.') return false; ++p;
    d = kstd::parse_u32(p); while (*p >= '0' && *p <= '9') ++p;
    *ip = (a << 24) | (b << 16) | (c << 8) | d;
    uint16_t prt = 80;
    if (*p == ':') { ++p; prt = (uint16_t)kstd::parse_u32(p); while (*p >= '0' && *p <= '9') ++p; }
    *port = prt;
    *path = (*p == '/') ? p : "/";
    return true;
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
    put32(f + 38, kGateway);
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
        int k = 0;
        if (v == 0) { num[0] = '0'; num[1] = 0; return; }
        char t[12];
        int n2 = 0;
        while (v > 0 && n2 < 11) { t[n2++] = (char)('0' + v % 10); v /= 10; }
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
    kstd::append_str(out, ", rx queue ", (size_t)len);
    fmt((int)g_rx_qsz);
    kstd::append_str(out, num, (size_t)len);
}

bool Net::probe() {
    if (ready_) return true;
    PciDev d;
    if (!pci_find_class(0x020000, &d)) {
        kstd::copy(status_, "no ethernet controller", sizeof(status_));
        return false;
    }
    if (!(d.vendor == 0x1AF4 && (d.device == 0x1000 || d.device == 0x1041))) {
        kstd::copy(status_, "no virtio-net (pci 1af4:1000)", sizeof(status_));
        return false;
    }
    if (!(d.bar[0] & 1)) {
        kstd::copy(status_, "virtio BAR0 is not I/O space", sizeof(status_));
        return false;
    }
    g_io = (uint16_t)(d.bar[0] & 0xFFFC);
    pci_enable_io_mem(d.bus, d.dev, d.fn);

    hw::outb(g_io + kStatus, 0);
    hw::outb(g_io + kStatus, kAck | kDriver);
    hw::outl(g_io + kGuestFeatures, 1u << 5);       /* VIRTIO_NET_F_MAC only */

    /* MAC from the device config (offset 0x14 in the legacy I/O bar) */
    for (int i = 0; i < 6; ++i) g_our_mac[i] = (uint8_t)hw::inb(g_io + kConfig + i);

    for (uint32_t i = 0; i < sizeof(g_rxq); ++i) g_rxq[i] = 0;
    for (uint32_t i = 0; i < sizeof(g_txq); ++i) g_txq[i] = 0;

    hw::outw(g_io + kQueueSelect, 0);
    g_rx_qsz = hw::inw(g_io + kQueueSize);
    if (g_rx_qsz < kRxBufs || g_rx_qsz > 256) {
        kstd::copy(status_, "rx queue size out of range", sizeof(status_));
        return false;
    }
    hw::outl(g_io + kQueuePfn, (uint32_t)(uintptr_t)g_rxq >> 12);

    hw::outw(g_io + kQueueSelect, 1);
    g_tx_qsz = hw::inw(g_io + kQueueSize);
    if (g_tx_qsz < 2 || g_tx_qsz > 256) {
        kstd::copy(status_, "tx queue size out of range", sizeof(status_));
        return false;
    }
    hw::outl(g_io + kQueuePfn, (uint32_t)(uintptr_t)g_txq >> 12);

    g_rx_used_seen = 0;
    g_tx_used_seen = 0;
    for (uint16_t i = 0; i < kRxBufs; ++i) post_rx(i);
    hw::outw(g_io + kQueueNotify, 0);

    hw::outb(g_io + kStatus, kAck | kDriver | kDriverOk);
    if (hw::inb(g_io + kStatus) & kFailed) {
        kstd::copy(status_, "virtio refused to start", sizeof(status_));
        return false;
    }
    (void)hw::inb(g_io + kStatus + 1);   /* ack ISR */
    /* keep the rx queue as the selected one, then kick it */
    hw::outw(g_io + kQueueSelect, 0);
    hw::outl(g_io + kQueuePfn, (uint32_t)(uintptr_t)g_rxq >> 12);
    hw::outw(g_io + kQueueSelect, 1);
    hw::outl(g_io + kQueuePfn, (uint32_t)(uintptr_t)g_txq >> 12);
    hw::outw(g_io + kQueueNotify, 0);

    ip_ = g_our_ip;
    mac_[0] = 0;
    char b[3];
    for (int i = 0; i < 6; ++i) {
        kstd::append_str(mac_, kstd::hex_byte_buf(g_our_mac[i], b), sizeof(mac_));
        if (i != 5) kstd::append_str(mac_, ":", sizeof(mac_));
    }
    kstd::copy(status_, "virtio-net up, 10.0.2.15/24", sizeof(status_));
    ready_ = true;
    return true;
}

int Net::http_get(const char* url, uint8_t* out, int max, char* err, int errlen) {
    if (!ready_ && !probe()) {
        kstd::copy(err, "no usable network card", errlen);
        return -1;
    }
    uint32_t ip = 0;
    uint16_t port = 0;
    const char* path = nullptr;
    if (!parse_url(url, &ip, &port, &path)) {
        kstd::copy(err, "apj can only fetch plain http://", errlen);
        return -1;
    }
    if ((ip & kNetmask) != (g_our_ip & kNetmask)) {
        kstd::copy(err, "mirror is outside 10.0.2.0/24", errlen);
        return -1;
    }
    if (!arp_learn(kGateway, g_gw_mac, 250000)) {
        kstd::copy(err, "no ARP reply from the gateway", errlen);
        return -1;
    }
    if (ip != kGateway && !arp_learn(ip, g_gw_mac, 250000)) {
        kstd::copy(err, "no ARP reply from the mirror", errlen);
        return -1;
    }

    g_dst_ip = ip;
    g_dst_port = port;
    g_sport = (uint16_t)(40000 + (g_snd_seq & 0x3FF));
    g_snd_seq += 0x1234;

    char req[400];
    kstd::copy(req, "GET ", sizeof(req));
    kstd::append_str(req, path, sizeof(req));
    kstd::append_str(req, " HTTP/1.0\r\nHost: 10.0.2.2\r\nUser-Agent: apj-1.0\r\n"
                           "Connection: close\r\n\r\n", sizeof(req));

    int rc = http_exchange(out, max, req);
    if (rc < 0) {
        if (rc == -1202) kstd::copy(err, "mirror answered with a non-200 status", errlen);
        else if (rc == -1200) kstd::copy(err, "mirror did not answer the SYN", errlen);
        else kstd::copy(err, "http exchange failed", errlen);
        return -1;
    }
    return rc;
}

}  // namespace nova
