/*
 * Every address leads to the device while the hotspot is open.
 *
 * A guest's TCP, UDP or ping packet to an address that is not the hotspot's has
 * its destination rewritten to the hotspot's address on the way in, and the
 * device's replies carry the address the guest wrote to on the way out, so
 * http://1.2.3.4/ opens the setup page and a DNS server set in the phone
 * gets the hotspot's DNS answers. HTTPS to anywhere meets a closed port and
 * is refused at once. The device also answers ARP for every address of the
 * hotspot's subnet but the guests' own, so an address there that is not the
 * device's reaches it too. Works on the lwIP netif of the hotspot, by
 * wrapping its input and output functions.
 *
 * SPDX-License-Identifier: MIT
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/prot/ethernet.h"
#include "lwip/prot/ip4.h"
#include "catchall.h"

#define SLOTS   48      /* connections remembered */
#define GUESTS  16      /* guest addresses remembered */
#define PROTO_ICMP 1
#define PROTO_TCP 6
#define PROTO_UDP 17

typedef struct {
    uint32_t guest;     /* guest address and port (or ping id), network order */
    uint16_t port;
    uint8_t  proto;
    uint32_t wrote_to;  /* the address the guest used */
    uint32_t used;      /* age, for replacing the oldest */
} slot_t;

static struct netif *s_netif;
static netif_input_fn s_input;
static netif_output_fn s_output;
static slot_t s_slot[SLOTS];
static uint32_t s_clock;
static uint32_t s_guest[GUESTS];
static int s_guest_next;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

/* RFC 1624 incremental update of a ones' complement checksum, for a 32-bit
 * field that changed from old to new (both network order). */
static void csum_fix(uint8_t *sum, uint32_t old, uint32_t new)
{
    uint32_t c = (uint16_t)~((sum[0] << 8) | sum[1]);
    const uint8_t *o = (const uint8_t *)&old, *n = (const uint8_t *)&new;
    c += (uint16_t)~((o[0] << 8) | o[1]);
    c += (uint16_t)~((o[2] << 8) | o[3]);
    c += (n[0] << 8) | n[1];
    c += (n[2] << 8) | n[3];
    while (c >> 16) {
        c = (c & 0xffff) + (c >> 16);
    }
    c = (uint16_t)~c;
    sum[0] = c >> 8;
    sum[1] = c & 0xff;
}

/* Rewrites one address of an IPv4 packet (src = true: the source) and the
 * checksums that cover it. ip points at the IP header, len bytes long. */
static void rewrite(uint8_t *ip, int len, bool src, uint32_t to)
{
    int hl = (ip[0] & 0x0f) * 4;
    uint8_t *field = ip + (src ? 12 : 16);
    uint32_t from;
    memcpy(&from, field, 4);
    memcpy(field, &to, 4);
    csum_fix(ip + 10, from, to);
    if (ip[9] == PROTO_TCP && len >= hl + 18) {
        csum_fix(ip + hl + 16, from, to);
    } else if (ip[9] == PROTO_UDP && len >= hl + 8 && (ip[hl + 6] | ip[hl + 7])) {
        csum_fix(ip + hl + 6, from, to);
    }
}

/* An address the device would not answer at: neither its own, nor a
 * broadcast, multicast, loopback or zero address. (Addresses are in network
 * order, so byte 0 is the first octet.) */
static bool foreign(uint32_t addr, uint32_t self, uint32_t mask)
{
    uint8_t first = ((const uint8_t *)&addr)[0];
    return addr != self && addr != 0xffffffff && addr != (self | ~mask) && addr != 0 &&
           first < 224 && first != 127;
}

static void guest_seen(uint32_t addr)
{
    portENTER_CRITICAL(&s_lock);
    bool known = false;
    for (int i = 0; i < GUESTS && !known; i++) {
        known = s_guest[i] == addr;
    }
    if (!known) {
        s_guest[s_guest_next] = addr;
        s_guest_next = (s_guest_next + 1) % GUESTS;
    }
    portEXIT_CRITICAL(&s_lock);
}

static bool is_guest(uint32_t addr)
{
    bool known = false;
    portENTER_CRITICAL(&s_lock);
    for (int i = 0; i < GUESTS && !known; i++) {
        known = s_guest[i] == addr;
    }
    portEXIT_CRITICAL(&s_lock);
    return known;
}

/* An ARP request for an address of the subnet that is neither the device's
 * (lwIP answers that) nor a guest's gets the device's MAC as the answer.
 * Requests with no sender address (a guest probing the address it was
 * given) and announcements are left alone. Returns true when answered. */
static bool arp_answer(struct pbuf *p, struct netif *nif)
{
    uint8_t *a = (uint8_t *)p->payload + SIZEOF_ETH_HDR;
    if (p->len < SIZEOF_ETH_HDR + 28 || a[0] != 0 || a[1] != 1 || a[2] != 0x08 || a[3] != 0 ||
        a[4] != 6 || a[5] != 4 || a[6] != 0 || a[7] != 1) {
        return false;   /* not an Ethernet/IPv4 request */
    }
    uint32_t sender, target, self = ip4_addr_get_u32(netif_ip4_addr(nif));
    uint32_t mask = ip4_addr_get_u32(netif_ip4_netmask(nif));
    memcpy(&sender, a + 14, 4);
    memcpy(&target, a + 24, 4);
    if (sender == 0) {
        return false;
    }
    guest_seen(sender);
    if (target == sender || target == self || (target & mask) != (self & mask) ||
        target == (self | ~mask) || target == (self & mask) || is_guest(target)) {
        return false;
    }
    struct pbuf *r = pbuf_alloc(PBUF_RAW, SIZEOF_ETH_HDR + 28, PBUF_RAM);
    if (!r) {
        return false;
    }
    uint8_t *e = r->payload, *b = e + SIZEOF_ETH_HDR;
    memcpy(e, (uint8_t *)p->payload + 6, 6);    /* to the asker */
    memcpy(e + 6, nif->hwaddr, 6);
    e[12] = 0x08;
    e[13] = 0x06;
    memcpy(b, a, 6);                            /* same hardware and protocol types */
    b[6] = 0;
    b[7] = 2;                                   /* reply */
    memcpy(b + 8, nif->hwaddr, 6);              /* target's MAC: ours */
    memcpy(b + 14, &target, 4);
    memcpy(b + 18, a + 8, 6);                   /* back to the asker */
    memcpy(b + 24, &sender, 4);
    nif->linkoutput(nif, r);
    pbuf_free(r);
    return true;
}

/* Finds what tells a guest's flows apart: for TCP and UDP the guest's port,
 * for ping the echo identifier. inbound: a packet from the guest (its port
 * is the source), else one to it. False for anything else: other ICMP
 * messages and protocols, and fragments, whose later parts carry no port. */
static bool flow_key(const uint8_t *ip, int len, bool inbound, uint16_t *key)
{
    int hl = (ip[0] & 0x0f) * 4;
    uint16_t frag = (ip[6] << 8) | ip[7];
    if ((ip[0] >> 4) != 4 || (frag & 0x3fff) != 0 || len < hl + 8) {
        return false;
    }
    switch (ip[9]) {
    case PROTO_TCP:
    case PROTO_UDP:
        memcpy(key, ip + hl + (inbound ? 0 : 2), 2);
        return true;
    case PROTO_ICMP:
        if (ip[hl] != (inbound ? 8 : 0)) {  /* echo request in, echo reply out */
            return false;
        }
        memcpy(key, ip + hl + 4, 2);
        return true;
    default:
        return false;
    }
}

static err_t on_input(struct pbuf *p, struct netif *nif)
{
    uint8_t *eth = p->payload;
    if (p->len >= SIZEOF_ETH_HDR && eth[12] == 0x08 && eth[13] == 0x06 && arp_answer(p, nif)) {
        pbuf_free(p);
        return ERR_OK;
    }
    if (p->len >= SIZEOF_ETH_HDR + IP_HLEN && eth[12] == 0x08 && eth[13] == 0x00) {
        uint8_t *ip = eth + SIZEOF_ETH_HDR;
        int len = p->len - SIZEOF_ETH_HDR;
        uint32_t dst, src, self = ip4_addr_get_u32(netif_ip4_addr(nif));
        uint32_t mask = ip4_addr_get_u32(netif_ip4_netmask(nif));
        uint16_t key;
        memcpy(&dst, ip + 16, 4);
        memcpy(&src, ip + 12, 4);
        if (src && (src & mask) == (self & mask)) {
            guest_seen(src);
        }
        bool to_guest = (dst & mask) == (self & mask) && is_guest(dst);  /* left alone, as its ARP */
        if (foreign(dst, self, mask) && !to_guest && flow_key(ip, len, true, &key)) {
            portENTER_CRITICAL(&s_lock);
            slot_t *use = &s_slot[0];
            for (int i = 0; i < SLOTS; i++) {
                slot_t *s = &s_slot[i];
                if (s->guest == src && s->port == key && s->proto == ip[9]) {
                    use = s;
                    break;
                }
                if (s->used < use->used) {
                    use = s;    /* the least recently used, unless the flow is known */
                }
            }
            use->guest = src;
            use->port = key;
            use->proto = ip[9];
            use->wrote_to = dst;
            use->used = ++s_clock;
            portEXIT_CRITICAL(&s_lock);
            rewrite(ip, len, false, self);
        }
    }
    return s_input(p, nif);
}

static err_t on_output(struct netif *nif, struct pbuf *p, const ip4_addr_t *next)
{
    uint8_t *ip = p->payload;
    uint16_t key;
    if (p->len >= IP_HLEN && flow_key(ip, p->len, false, &key)) {
        uint32_t dst, wrote_to = 0;
        memcpy(&dst, ip + 16, 4);
        portENTER_CRITICAL(&s_lock);
        for (int i = 0; i < SLOTS; i++) {
            slot_t *s = &s_slot[i];
            if (s->guest == dst && s->port == key && s->proto == ip[9]) {
                wrote_to = s->wrote_to;
                s->used = ++s_clock;
                break;
            }
        }
        portEXIT_CRITICAL(&s_lock);
        if (wrote_to) {
            rewrite(ip, p->len, true, wrote_to);
        }
    }
    return s_output(nif, p, next);
}

void catchall_guest(uint32_t addr)
{
    if (addr) {
        guest_seen(addr);
    }
}

void catchall_start(esp_netif_t *ap)
{
    struct netif *nif = esp_netif_get_netif_impl(ap);
    if (!nif || s_netif) {
        return;
    }
    memset(s_slot, 0, sizeof(s_slot));
    memset(s_guest, 0, sizeof(s_guest));
    s_netif = nif;
    s_input = nif->input;
    s_output = nif->output;
    nif->input = on_input;
    nif->output = on_output;
}

void catchall_stop(void)
{
    if (s_netif) {
        s_netif->input = s_input;
        s_netif->output = s_output;
        s_netif = NULL;
    }
}
