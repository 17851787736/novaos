#pragma once
#include <stdint.h>

namespace nova {

/* 1.0 network: virtio-net (legacy PCI) + the smallest IPv4 stack that can
 * carry one HTTP GET.  There is no DHCP and no DNS on purpose - the guest
 * sits at 10.0.2.15/24 and talks to a mirror at 10.0.2.2, which is exactly
 * what QEMU's user-mode network (= UTM's shared network) hands out.  That
 * is enough for `apj` to pull /app/app.txt and /jsu/jsu.txt off a mirror. */
class Net {
public:
    bool probe();                 /* find the NIC and bring the queues up */
    bool ready() const { return ready_; }
    const char* status() const { return status_; }
    const char* mac() const { return mac_; }
    uint32_t local_ip() const { return ip_; }

    /* GET http://<ipv4|host>[:port]/<path>.  The body is copied into `out`
     * (NUL-terminated, at most `max` bytes).  Returns the body length, or
     * -1 with a short English reason in `err`. */
    int http_get(const char* url, uint8_t* out, int max, char* err, int errlen);

    /* One-line diagnostic: TX completion, frames seen, ARP replies. */
    void diagnose(char* out, int len);

    /* Copies `src` into `dst` resolving `ip:port`: both must be literals
     * (10.0.2.2:8000).  Returns false when the URL is not http://. */
    static bool parse_url(const char* url, uint32_t* ip, uint16_t* port,
                          const char** path);

private:
    bool ready_ = false;
    char status_[40] = "not probed";
    char mac_[18] = "00:00:00:00:00:00";
    uint16_t io_ = 0;
    uint16_t rx_qsz_ = 0;
    uint16_t tx_qsz_ = 0;
    uint32_t ip_ = 0x0A00020F;    /* 10.0.2.15 */
};

extern Net net;

}  // namespace nova
