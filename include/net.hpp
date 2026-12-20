#pragma once
#include <stdint.h>

namespace nova {

/* 1.1 network: a thin driver layer over two cards (virtio-net and the Intel
 * 82540EM "e1000") plus the smallest IPv4 stack that can carry a DHCP lease,
 * a DNS lookup and one HTTP GET.
 *
 * Configuration is no longer baked in: `net up` runs DHCP, `net static` writes
 * the four numbers by hand.  Nothing is assumed about 10.0.2.x any more - on
 * QEMU's user-mode network DHCP hands out 10.0.2.15/24, gateway 10.0.2.2,
 * DNS 10.0.2.3, and that is simply what shows up in the lease. */
class Net {
public:
    /* Find a card and bring the rings up.  virtio-net wins over e1000 when
     * both are present. */
    bool probe();
    bool ready() const { return ready_; }
    bool configured() const { return configured_; }

    const char* status() const { return status_; }
    const char* mac() const { return mac_; }
    const char* driver() const { return drv_; }
    const char* source() const { return cfg_src_; }   /* dhcp / static / - */

    uint32_t local_ip() const { return ip_; }
    uint32_t gateway() const { return gw_; }
    uint32_t netmask() const { return mask_; }
    uint32_t dns() const { return dns_; }
    uint32_t lease_secs() const { return lease_; }

    /* Ask the DHCP server on the wire; on success ip_/mask_/gw_/dns_ are set
     * and source() becomes "dhcp".  Returns false with an English reason. */
    bool dhcp(char* err, int errlen);
    /* Hard-code the four numbers (dns may be 0 = use the gateway). */
    bool use_static(uint32_t ip, uint32_t mask, uint32_t gw, uint32_t dns,
                    char* err, int errlen);
    /* Forget the lease and go back to "card up, unconfigured". */
    void down();

    /* Resolve a dotted quad or a host name (A records only). */
    bool resolve(const char* host, uint32_t* out_ip);

    /* GET http://<ipv4|host>[:port]/<path>.  The body is copied into `out`
     * (NUL-terminated, at most `max` bytes).  Returns the body length, or
     * -1 with a short English reason in `err`. */
    int http_get(const char* url, uint8_t* out, int max, char* err, int errlen);
    int http_head(const char* url, uint8_t* out, int max, char* err, int errlen);

    /* One-line diagnostic: TX completion, frames seen, ARP replies. */
    void diagnose(char* out, int len);

    /* Literal-only URL splitter, kept for callers that already resolved. */
    static bool parse_url(const char* url, uint32_t* ip, uint16_t* port,
                          const char** path);
    /* "10.0.2.15" -> 0x0A00020F.  Returns false when it is not a dotted quad. */
    static bool parse_ipv4(const char* s, uint32_t* out);
    static void ip_str(uint32_t ip, char* out, int len);

private:
    int fetch(const char* url, uint8_t* out, int max, char* err, int errlen, bool raw);
    bool ready_ = false;
    bool configured_ = false;
    char status_[56] = "not probed";
    char mac_[18] = "00:00:00:00:00:00";
    char drv_[20] = "-";
    char cfg_src_[8] = "-";
    uint32_t ip_ = 0;
    uint32_t gw_ = 0;
    uint32_t mask_ = 0;
    uint32_t dns_ = 0;
    uint32_t lease_ = 0;
};

extern Net net;

}  // namespace nova
