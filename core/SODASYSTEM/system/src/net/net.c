/* net.c - 以太网、ARP、IPv4、ICMP、回环与 socket 管理 */
#include "net.h"
#include "net_internal.h"
#include "clock.h"
#include "e1000.h"
#include "heap.h"
#include "hpet.h"
#include "kernel.h"
#include "lib.h"
#include "sched.h"
#include "spinlock.h"

#define NET_ETH_TYPE_IP   0x0800
#define NET_ETH_TYPE_ARP  0x0806
#define NET_ARP_TABLE     16
#define NET_ARP_TIMEOUT   120000u

#define NET_RX_QUEUE      8

typedef struct {
    uint32_t ip;
    uint8_t  mac[6];
    uint32_t age_ms;
    int      valid;
} arp_entry_t;

static net_device_t devices[NET_MAX_DEVICES];
static int device_count;
static net_iface_t net_interface;

static arp_entry_t arp_entries[NET_ARP_TABLE];
static net_socket_t sockets[NET_MAX_SOCKETS];

typedef struct {
    net_device_t* dev;
    uint32_t len;
    uint8_t  data[NET_FRAME_MAX];
} net_rx_slot_t;

static net_rx_slot_t* rx_queue;
static volatile uint32_t rx_head;
static volatile uint32_t rx_tail;
static spinlock_t rx_lock = SPINLOCK_INIT;

static volatile int net_poll_running;
static volatile int ping_got;
static uint32_t ping_id;
static uint32_t ping_seq;
static uint32_t ping_src;
static uint64_t ping_reply_us;
static volatile int ping_waiting;

static uint32_t ip_ident;

static uint16_t get_u16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get_u32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void put_u16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put_u32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

uint32_t net_checksum_add(uint32_t sum, const void* data, uint32_t len) {
    const uint8_t* p = (const uint8_t*)data;
    while (len > 1) {
        sum += ((uint32_t)p[0] << 8) | p[1];
        p += 2;
        len -= 2;
    }
    if (len & 1) sum += (uint32_t)p[0] << 8;
    return sum;
}

uint16_t net_checksum_finish(uint32_t sum) {
    while (sum >> 16) sum = (sum & 0xFFFFu) + (sum >> 16);
    return (uint16_t)(~sum & 0xFFFFu);
}

uint16_t net_checksum(const void* data, uint32_t len) {
    return net_checksum_finish(net_checksum_add(0, data, len));
}

uint16_t net_checksum_pseudo(uint32_t src, uint32_t dst, uint8_t proto,
                             const void* data, uint32_t len) {
    uint32_t sum = 0;
    uint32_t s = net_htonl(src);
    uint32_t d = net_htonl(dst);
    uint8_t  p[4];

    sum = net_checksum_add(sum, &s, 4);
    sum = net_checksum_add(sum, &d, 4);
    p[0] = 0;
    p[1] = proto;
    p[2] = (uint8_t)(len >> 8);
    p[3] = (uint8_t)len;
    sum = net_checksum_add(sum, p, 4);
    sum = net_checksum_add(sum, data, len);
    return net_checksum_finish(sum);
}

uint32_t net_random(void) {
    static uint32_t state = 0x9E3779B9u;
    uint32_t lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    state ^= lo ^ (hi << 16);
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

uint32_t net_now_us(void) {
    if (hpet_ready()) {
        uint64_t freq = hpet_freq_hz();
        if (freq) return (uint32_t)((hpet_counter() * 1000000ULL) / freq);
    }
    return clock_ms() * 1000u;
}

void net_wait_ms(uint32_t ms) {
    if (ms == 0) return;
    if (sched_ready() && ms >= 10) thread_sleep_ms(ms);
    else clock_delay_us((uint64_t)ms * 1000u);
}

int net_parse_ip(const char* s, uint32_t* ip) {
    uint32_t value = 0;
    int parts = 0;

    if (!s || !ip) return -1;

    while (parts < 4) {
        uint32_t octet = 0;
        int digits = 0;

        while (*s >= '0' && *s <= '9') {
            octet = octet * 10u + (uint32_t)(*s - '0');
            if (octet > 255) return -1;
            digits++;
            s++;
        }
        if (digits == 0) return -1;

        value = (value << 8) | octet;
        parts++;

        if (parts < 4) {
            if (*s != '.') return -1;
            s++;
        }
    }

    if (*s != 0) return -1;
    *ip = value;
    return 0;
}

int net_parse_port(const char* s, uint16_t* port) {
    uint32_t value = 0;
    if (!s || !*s || !port) return -1;
    while (*s) {
        if (*s < '0' || *s > '9') return -1;
        value = value * 10u + (uint32_t)(*s - '0');
        if (value > 65535) return -1;
        s++;
    }
    if (value == 0) return -1;
    *port = (uint16_t)value;
    return 0;
}

const char* net_ip_string(uint32_t ip, char* buf) {
    static char fallback[16];
    char* out = buf ? buf : fallback;
    char* p = out;

    for (int i = 0; i < 4; i++) {
        uint8_t octet = (uint8_t)(ip >> (24 - i * 8));
        if (octet >= 100) *p++ = (char)('0' + octet / 100);
        if (octet >= 10)  *p++ = (char)('0' + (octet / 10) % 10);
        *p++ = (char)('0' + octet % 10);
        if (i < 3) *p++ = '.';
    }
    *p = 0;
    return out;
}

net_device_t* net_device_add(const char* name, const uint8_t* mac, int irq) {
    if (device_count >= NET_MAX_DEVICES) return 0;

    net_device_t* dev = &devices[device_count++];
    memset(dev, 0, sizeof(*dev));

    size_t i = 0;
    if (name) {
        for (; name[i] && i < sizeof(dev->name) - 1; i++) dev->name[i] = name[i];
    }
    dev->name[i] = 0;
    if (mac) memcpy(dev->mac, mac, 6);
    dev->irq = irq;
    dev->mtu = 1500;
    return dev;
}

net_device_t* net_device_get(int index) {
    if (index < 0 || index >= device_count) return 0;
    return &devices[index];
}

int net_device_count(void) {
    return device_count;
}

static net_device_t* net_active_device(void) {
    for (int i = 0; i < device_count; i++) {
        if (devices[i].link_up) return &devices[i];
    }
    return device_count ? &devices[0] : 0;
}

net_iface_t* net_iface(void) {
    return &net_interface;
}

int net_iface_configured(void) {
    return net_interface.configured;
}

int net_set_ip(uint32_t ip, uint32_t netmask, uint32_t gateway, uint32_t dns) {
    net_interface.ip = ip;
    net_interface.netmask = netmask;
    net_interface.gateway = gateway;
    net_interface.dns = dns;
    net_interface.configured = ip != 0;
    return 0;
}

int net_ready(void) {
    return device_count > 0;
}

int net_link_up(void) {
    for (int i = 0; i < device_count; i++) {
        if (devices[i].link_up) return 1;
    }
    return 0;
}

void net_device_rx(net_device_t* dev, const uint8_t* data, uint32_t len) {
    if (!dev || !data || !rx_queue) return;
    if (len > NET_FRAME_MAX) len = NET_FRAME_MAX;
    if (len < 14) {
        dev->rx_dropped++;
        return;
    }

    uint64_t flags = spin_lock_irqsave(&rx_lock);
    uint32_t next = (rx_tail + 1) % NET_RX_QUEUE;
    if (next == rx_head) {
        dev->rx_dropped++;
        spin_unlock_irqrestore(&rx_lock, flags);
        return;
    }

    net_rx_slot_t* slot = &rx_queue[rx_tail];
    slot->dev = dev;
    slot->len = len;
    memcpy(slot->data, data, len);
    rx_tail = next;

    spin_unlock_irqrestore(&rx_lock, flags);
}

static int net_eth_send(const uint8_t dst_mac[6], uint16_t type,
                        const void* payload, uint32_t len) {
    net_device_t* dev = net_active_device();
    if (!dev || !dev->send) return -1;
    if (len + 14 > NET_FRAME_MAX) return -2;

    uint8_t frame[NET_FRAME_MAX];
    memcpy(frame, dst_mac, 6);
    memcpy(frame + 6, dev->mac, 6);
    put_u16(frame + 12, type);
    memcpy(frame + 14, payload, len);

    return dev->send(dev, frame, len + 14);
}

/* ---------- ARP ---------- */
static arp_entry_t* arp_find(uint32_t ip) {
    for (int i = 0; i < NET_ARP_TABLE; i++) {
        if (arp_entries[i].valid && arp_entries[i].ip == ip) return &arp_entries[i];
    }
    return 0;
}

int net_arp_add(uint32_t ip, const uint8_t mac[6]) {
    arp_entry_t* entry = arp_find(ip);
    if (!entry) {
        for (int i = 0; i < NET_ARP_TABLE; i++) {
            if (!arp_entries[i].valid) {
                entry = &arp_entries[i];
                break;
            }
        }
    }
    if (!entry) {
        uint32_t oldest = 0;
        for (int i = 0; i < NET_ARP_TABLE; i++) {
            uint32_t age = clock_ms() - arp_entries[i].age_ms;
            if (age >= oldest) {
                oldest = age;
                entry = &arp_entries[i];
            }
        }
    }
    if (!entry) return -1;

    entry->ip = ip;
    memcpy(entry->mac, mac, 6);
    entry->age_ms = clock_ms();
    entry->valid = 1;
    return 0;
}

static void arp_send_request(uint32_t target_ip) {
    uint8_t packet[28];
    uint8_t mac[6];
    net_device_t* dev = net_active_device();
    if (!dev) return;

    memset(mac, 0xFF, 6);
    put_u16(packet + 0, 1);
    put_u16(packet + 2, NET_ETH_TYPE_IP);
    packet[4] = 6;
    packet[5] = 4;
    put_u16(packet + 6, 1);
    memcpy(packet + 8, dev->mac, 6);
    put_u32(packet + 14, net_interface.ip);
    memset(packet + 18, 0, 6);
    put_u32(packet + 24, target_ip);

    (void)net_eth_send(mac, NET_ETH_TYPE_ARP, packet, sizeof(packet));
}

static void arp_send_reply(uint32_t target_ip, const uint8_t target_mac[6]) {
    uint8_t packet[28];
    net_device_t* dev = net_active_device();
    if (!dev) return;

    put_u16(packet + 0, 1);
    put_u16(packet + 2, NET_ETH_TYPE_IP);
    packet[4] = 6;
    packet[5] = 4;
    put_u16(packet + 6, 2);
    memcpy(packet + 8, dev->mac, 6);
    put_u32(packet + 14, net_interface.ip);
    memcpy(packet + 18, target_mac, 6);
    put_u32(packet + 24, target_ip);

    (void)net_eth_send(target_mac, NET_ETH_TYPE_ARP, packet, sizeof(packet));
}

void net_arp_input(const uint8_t* data, uint32_t len) {
    if (len < 28) return;
    if (get_u16(data + 0) != 1) return;
    if (get_u16(data + 2) != NET_ETH_TYPE_IP) return;
    if (data[4] != 6 || data[5] != 4) return;

    uint16_t op = get_u16(data + 6);
    uint32_t sender_ip = get_u32(data + 14);
    uint8_t sender_mac[6];
    uint32_t target_ip = get_u32(data + 24);
    memcpy(sender_mac, data + 8, 6);

    if (sender_ip != 0) net_arp_add(sender_ip, sender_mac);

    if (op == 1 && net_interface.configured && target_ip == net_interface.ip) {
        arp_send_reply(sender_ip, sender_mac);
    }
}

int net_arp_lookup(uint32_t ip, uint8_t mac[6], uint32_t timeout_ms) {
    if (!mac) return -1;

    if (ip == NET_IP_BROADCAST) {
        memset(mac, 0xFF, 6);
        return 0;
    }

    arp_entry_t* entry = arp_find(ip);
    if (entry && (clock_ms() - entry->age_ms) < NET_ARP_TIMEOUT) {
        memcpy(mac, entry->mac, 6);
        return 0;
    }

    for (int attempt = 0; attempt < 3; attempt++) {
        arp_send_request(ip);

        uint32_t waited = 0;
        while (waited < timeout_ms) {
            net_poll();
            entry = arp_find(ip);
            if (entry && (clock_ms() - entry->age_ms) < NET_ARP_TIMEOUT) {
                memcpy(mac, entry->mac, 6);
                return 0;
            }
            net_wait_ms(1);
            waited++;
        }
    }

    return -1;
}

int net_arp_resolve(uint32_t ip, uint8_t mac[6], uint32_t timeout_ms) {
    return net_arp_lookup(ip, mac, timeout_ms);
}

void net_arp_timer(void) {
    uint32_t now = clock_ms();
    for (int i = 0; i < NET_ARP_TABLE; i++) {
        if (arp_entries[i].valid && (now - arp_entries[i].age_ms) > NET_ARP_TIMEOUT) {
            arp_entries[i].valid = 0;
        }
    }
}

/* ---------- IPv4 ---------- */
static int ip_build(uint8_t* packet, uint32_t src, uint32_t dst,
                    uint8_t proto, const void* payload, uint32_t len) {
    if (len > 1480) return -1;

    packet[0] = 0x45;
    packet[1] = 0;
    put_u16(packet + 2, (uint16_t)(20 + len));
    put_u16(packet + 4, (uint16_t)(ip_ident++ & 0xFFFF));
    put_u16(packet + 6, 0x4000);
    packet[8] = 64;
    packet[9] = proto;
    put_u16(packet + 10, 0);
    put_u32(packet + 12, src);
    put_u32(packet + 16, dst);
    put_u16(packet + 10, net_checksum(packet, 20));

    if (len) memcpy(packet + 20, payload, len);
    return (int)(20 + len);
}

int net_send_ip_raw(const uint8_t dst_mac[6], uint32_t src_ip, uint32_t dst_ip,
                    uint8_t proto, const void* payload, uint32_t len) {
    uint8_t packet[NET_FRAME_MAX];
    int total = ip_build(packet, src_ip, dst_ip, proto, payload, len);
    if (total < 0) return -1;
    return net_eth_send(dst_mac, NET_ETH_TYPE_IP, packet, (uint32_t)total);
}

int net_send_ip(uint32_t dst_ip, uint8_t proto, const void* payload, uint32_t len) {
    if (len > 1480) return -1;

    if ((dst_ip >> 24) == 127 || (net_interface.configured && dst_ip == net_interface.ip)) {
        uint8_t packet[NET_FRAME_MAX];
        uint32_t src = ((dst_ip >> 24) == 127) ? NET_IP_LOOPBACK : net_interface.ip;
        int total = ip_build(packet, src, dst_ip, proto, payload, len);
        if (total < 0) return -1;
        net_ip_input(packet, (uint32_t)total);
        return 0;
    }

    if (!net_interface.configured) return -2;

    uint8_t dst_mac[6];
    uint32_t subnet_broadcast = net_interface.ip | ~net_interface.netmask;
    if (dst_ip == NET_IP_BROADCAST || dst_ip == subnet_broadcast) {
        memset(dst_mac, 0xFF, 6);
    } else {
        uint32_t next_hop = dst_ip;
        if ((dst_ip & net_interface.netmask) != (net_interface.ip & net_interface.netmask)) {
            next_hop = net_interface.gateway;
        }
        if (net_arp_resolve(next_hop, dst_mac, 1000) != 0) return -3;
    }

    return net_send_ip_raw(dst_mac, net_interface.ip, dst_ip, proto, payload, len);
}

void net_ip_input(const uint8_t* data, uint32_t len) {
    if (!data || len < 20) return;
    if ((data[0] >> 4) != 4) return;

    uint32_t ihl = (uint32_t)(data[0] & 0x0F) * 4;
    if (ihl < 20 || len < ihl) return;

    uint32_t total = get_u16(data + 2);
    if (total < ihl || total > len) return;

    uint16_t frag = get_u16(data + 6);
    if (frag & 0x3FFFu) return;

    if (net_checksum(data, ihl) != 0) return;

    uint32_t src = get_u32(data + 12);
    uint32_t dst = get_u32(data + 16);
    uint8_t proto = data[9];

    int local = (dst == net_interface.ip) ||
                (dst == NET_IP_BROADCAST) ||
                (dst == 0) ||
                ((dst >> 24) == 127);

    if (!local && net_interface.configured &&
        dst == (net_interface.ip | ~net_interface.netmask)) {
        local = 1;
    }

    if (!local && proto == NET_IP_PROTO_UDP && total >= ihl + 8 &&
        get_u16(data + ihl + 2) == 68) {
        local = 1;
    }
    if (!local) return;

    const uint8_t* payload = data + ihl;
    uint32_t payload_len = total - ihl;

    switch (proto) {
        case NET_IP_PROTO_ICMP:
            net_icmp_input(src, dst, payload, payload_len);
            break;
        case NET_IP_PROTO_UDP:
            net_udp_input(src, dst, payload, payload_len);
            break;
        case NET_IP_PROTO_TCP:
            net_tcp_input(src, dst, payload, payload_len);
            break;
        default:
            break;
    }
}

/* ---------- ICMP ---------- */
void net_icmp_input(uint32_t src_ip, uint32_t dst_ip,
                    const uint8_t* data, uint32_t len) {
    (void)dst_ip;
    if (len < 8) return;
    if (net_checksum(data, len) != 0) return;

    uint8_t type = data[0];
    uint8_t code = data[1];

    if (type == 8 && code == 0) {
        uint8_t reply[NET_FRAME_MAX];
        if (len > sizeof(reply)) return;
        memcpy(reply, data, len);
        reply[0] = 0;
        reply[1] = 0;
        put_u16(reply + 2, 0);
        put_u16(reply + 2, net_checksum(reply, len));
        (void)net_send_ip(src_ip, NET_IP_PROTO_ICMP, reply, len);
        return;
    }

    if (type == 0 && code == 0 && ping_waiting) {
        if (get_u16(data + 4) == (uint16_t)ping_id &&
            get_u16(data + 6) == (uint16_t)ping_seq) {
            ping_src = src_ip;
            ping_reply_us = net_now_us();
            ping_got = 1;
        }
    }
}

int net_ping(uint32_t ip, uint32_t count, uint32_t timeout_ms) {
    if (!net_ready()) {
        kprintf("Ping: no network device\n");
        return -1;
    }
    if (count == 0) count = 4;
    if (timeout_ms == 0) timeout_ms = 1000;

    char buf[16];
    uint32_t received = 0;
    uint32_t total_ms = 0;

    kprintf("Ping %s with %u request(s):\n", net_ip_string(ip, buf),
            (unsigned int)count);

    ping_id = net_random() & 0xFFFF;
    ping_waiting = 1;

    for (uint32_t seq = 0; seq < count; seq++) {
        uint8_t request[64];
        uint32_t request_len = 32;

        memset(request, 0, sizeof(request));
        request[0] = 8;
        request[1] = 0;
        put_u16(request + 4, (uint16_t)ping_id);
        put_u16(request + 6, (uint16_t)seq);
        for (uint32_t i = 8; i < request_len; i++) request[i] = (uint8_t)(i + seq);
        put_u16(request + 2, net_checksum(request, request_len));

        ping_got = 0;
        ping_seq = seq;
        uint64_t start = net_now_us();

        int sent = net_send_ip(ip, NET_IP_PROTO_ICMP, request, request_len);
        if (sent != 0) {
            kprintf("Ping: send failed (%d)\n", sent);
            continue;
        }

        uint32_t waited = 0;
        while (!ping_got && waited < timeout_ms) {
            net_poll();
            if (ping_got) break;
            net_wait_ms(1);
            waited++;
        }

        if (ping_got) {
            uint32_t rtt = (uint32_t)(ping_reply_us - start);
            received++;
            total_ms += rtt / 1000u;
            kprintf("Ping: reply from %s seq=%u time=%u.%03u ms\n",
                    net_ip_string(ping_src, buf), (unsigned int)seq,
                    (unsigned int)(rtt / 1000u), (unsigned int)(rtt % 1000u));
        } else {
            kprintf("Ping: timeout seq=%u\n", (unsigned int)seq);
        }
    }

    ping_waiting = 0;
    kprintf("Ping: %u/%u replies, avg %u ms\n",
            (unsigned int)received, (unsigned int)count,
            (unsigned int)(received ? total_ms / received : 0));

    return received ? 0 : -1;
}

/* ---------- 接收分发 ---------- */
void net_receive(net_device_t* dev, const uint8_t* data, uint32_t len) {
    if (!dev || !data || len < 14) return;

    uint16_t type = get_u16(data + 12);
    if (type == NET_ETH_TYPE_ARP) {
        net_arp_input(data + 14, len - 14);
    } else if (type == NET_ETH_TYPE_IP) {
        if (len >= 14 + 20) {
            uint32_t src_ip = get_u32(data + 14 + 12);
            if (src_ip != 0) net_arp_add(src_ip, data + 6);
        }
        net_ip_input(data + 14, len - 14);
    } else {
        dev->rx_dropped++;
    }
}

void net_poll(void) {
    if (net_poll_running || !rx_queue) return;
    net_poll_running = 1;

    for (int i = 0; i < device_count; i++) {
        if (devices[i].poll) devices[i].poll(&devices[i]);
    }

    for (;;) {
        uint64_t flags = spin_lock_irqsave(&rx_lock);
        if (rx_head == rx_tail) {
            spin_unlock_irqrestore(&rx_lock, flags);
            break;
        }

        net_rx_slot_t slot;
        slot = rx_queue[rx_head];
        rx_head = (rx_head + 1) % NET_RX_QUEUE;
        spin_unlock_irqrestore(&rx_lock, flags);

        net_receive(slot.dev, slot.data, slot.len);
    }

    net_tcp_timer();
    net_arp_timer();
    net_poll_running = 0;
}

/* ---------- socket 管理 ---------- */
net_socket_t* net_socket_get(int fd) {
    if (fd < 1 || fd > NET_MAX_SOCKETS) return 0;
    net_socket_t* s = &sockets[fd - 1];
    return s->used ? s : 0;
}

net_socket_t* net_socket_alloc(int type) {
    for (int i = 0; i < NET_MAX_SOCKETS; i++) {
        if (!sockets[i].used) {
            memset(&sockets[i], 0, sizeof(sockets[i]));
            sockets[i].used = 1;
            sockets[i].type = type;
            sockets[i].tcp_state = NET_TCP_CLOSED;
            return &sockets[i];
        }
    }
    return 0;
}

void net_socket_free(net_socket_t* s) {
    if (!s) return;
    if (s->rxbuf) kfree(s->rxbuf);
    memset(s, 0, sizeof(*s));
}

net_socket_t* net_socket_find_port(uint16_t port, int type) {
    for (int i = 0; i < NET_MAX_SOCKETS; i++) {
        if (sockets[i].used && sockets[i].type == type &&
            sockets[i].local_port == port) {
            return &sockets[i];
        }
    }
    return 0;
}

net_socket_t* net_socket_find_tcp(uint16_t local_port, uint32_t remote_ip,
                                  uint16_t remote_port) {
    for (int i = 0; i < NET_MAX_SOCKETS; i++) {
        net_socket_t* s = &sockets[i];
        if (!s->used || s->type != NET_SOCK_TCP) continue;
        if (s->local_port != local_port) continue;
        if (s->tcp_remote_ip != remote_ip) continue;
        if (s->tcp_remote_port != remote_port) continue;
        if (s->tcp_state == NET_TCP_LISTEN || s->tcp_state == NET_TCP_CLOSED) continue;
        return s;
    }
    return 0;
}

net_socket_t* net_socket_find_listen(uint16_t local_port) {
    for (int i = 0; i < NET_MAX_SOCKETS; i++) {
        net_socket_t* s = &sockets[i];
        if (s->used && s->type == NET_SOCK_TCP &&
            s->tcp_state == NET_TCP_LISTEN && s->local_port == local_port) {
            return s;
        }
    }
    return 0;
}

int net_socket_first_free(void) {
    for (int i = 0; i < NET_MAX_SOCKETS; i++) {
        if (!sockets[i].used) return i + 1;
    }
    return -1;
}

uint16_t net_port_alloc(void) {
    static uint16_t next = 49152;

    for (uint32_t tries = 0; tries < 4096; tries++) {
        uint16_t port = next++;
        if (next < 49152) next = 49152;
        if (port == 0) continue;

        int used = 0;
        for (int i = 0; i < NET_MAX_SOCKETS; i++) {
            if (sockets[i].used && sockets[i].local_port == port) {
                used = 1;
                break;
            }
        }
        if (!used) return port;
    }

    return 49152;
}

int net_socket(int type) {
    if (type != NET_SOCK_UDP && type != NET_SOCK_TCP) return -1;

    net_socket_t* s = net_socket_alloc(type);
    if (!s) return -1;

    if (type == NET_SOCK_UDP) {
        if (net_udp_socket_init(s) != 0) {
            net_socket_free(s);
            return -1;
        }
    } else {
        s->rxbuf = kmalloc(NET_TCP_RX_SIZE);
        if (!s->rxbuf) {
            net_socket_free(s);
            return -1;
        }
        s->rx_size = NET_TCP_RX_SIZE;
        s->tcp_state = NET_TCP_CLOSED;
    }

    return (int)(s - sockets) + 1;
}

int net_bind(int fd, uint16_t port) {
    net_socket_t* s = net_socket_get(fd);
    if (!s) return -1;
    if (port == 0) {
        port = net_port_alloc();
        if (port == 0) return -1;
    }
    if (net_socket_find_port(port, s->type) && net_socket_find_port(port, s->type) != s) {
        return -1;
    }
    s->local_port = port;
    s->local_ip = net_interface.ip;
    return 0;
}

int net_connect(int fd, uint32_t ip, uint16_t port, uint32_t timeout_ms) {
    net_socket_t* s = net_socket_get(fd);
    if (!s || s->type != NET_SOCK_TCP) return -1;
    if (s->local_port == 0) {
        s->local_port = net_port_alloc();
        if (s->local_port == 0) return -1;
    }
    return net_tcp_connect(s, ip, port, timeout_ms);
}

int net_listen(int fd) {
    net_socket_t* s = net_socket_get(fd);
    if (!s || s->type != NET_SOCK_TCP) return -1;
    return net_tcp_listen(s);
}

int net_accept(int fd, uint32_t* ip, uint16_t* port, uint32_t timeout_ms) {
    net_socket_t* s = net_socket_get(fd);
    if (!s || s->type != NET_SOCK_TCP) return -1;
    return net_tcp_accept(s, ip, port, timeout_ms);
}

int net_send(int fd, const void* data, uint32_t len) {
    net_socket_t* s = net_socket_get(fd);
    if (!s || s->type != NET_SOCK_TCP) return -1;
    return net_tcp_send(s, data, len, 3000);
}

int net_sendto(int fd, uint32_t ip, uint16_t port,
               const void* data, uint32_t len) {
    net_socket_t* s = net_socket_get(fd);
    if (!s || s->type != NET_SOCK_UDP) return -1;
    if (s->local_port == 0) {
        s->local_port = net_port_alloc();
        if (s->local_port == 0) return -1;
        s->local_ip = net_interface.ip;
    }
    return net_udp_sendto(s, ip, port, data, len);
}

int net_recv(int fd, void* data, uint32_t len, uint32_t timeout_ms) {
    net_socket_t* s = net_socket_get(fd);
    if (!s) return -1;

    if (s->type == NET_SOCK_UDP) {
        return net_udp_recvfrom(s, data, len, 0, 0, timeout_ms);
    }
    return net_tcp_recv(s, data, len, timeout_ms);
}

int net_recvfrom(int fd, void* data, uint32_t len, uint32_t* ip,
                 uint16_t* port, uint32_t timeout_ms) {
    net_socket_t* s = net_socket_get(fd);
    if (!s || s->type != NET_SOCK_UDP) return -1;
    return net_udp_recvfrom(s, data, len, ip, port, timeout_ms);
}

int net_close(int fd) {
    net_socket_t* s = net_socket_get(fd);
    if (!s) return -1;
    if (s->type == NET_SOCK_TCP) net_tcp_close(s);
    else if (s->type == NET_SOCK_UDP) net_udp_socket_free(s);
    net_socket_free(s);
    return 0;
}

/* ---------- 初始化与输出 ---------- */
int net_init(void) {
    device_count = 0;
    rx_head = 0;
    rx_tail = 0;
    memset(&net_interface, 0, sizeof(net_interface));
    memset(arp_entries, 0, sizeof(arp_entries));
    memset(sockets, 0, sizeof(sockets));
    ping_waiting = 0;
    ip_ident = (uint16_t)net_random();

    rx_queue = kmalloc(sizeof(net_rx_slot_t) * NET_RX_QUEUE);
    if (!rx_queue) {
        kprintf("Net: RX queue allocation failed\n");
        return -1;
    }

    int result = e1000_init();
    if (result != 0) {
        kprintf("Net: no supported NIC (code %d)\n", result);
        return -1;
    }

    net_device_t* dev = net_device_get(0);
    if (dev->link_up) {
        if (net_dhcp() == 0) {
            net_interface.dhcp_bound = 1;
        } else {
            kprintf("Net: DHCP failed, IPv4 not configured\n");
        }
    }

    return 0;
}

int net_mask_prefix(uint32_t mask) {
    int bits = 0;
    while (mask & 0x80000000u) {
        bits++;
        mask <<= 1;
    }
    return bits;
}

void net_print_info(void) {
    kprintf("Net: devices=%d link=%s\n",
            device_count, net_link_up() ? "up" : "down");

    for (int i = 0; i < device_count; i++) {
        net_device_t* dev = &devices[i];
        kprintf("Net: %s mac %02x:%02x:%02x:%02x:%02x:%02x irq %d irqs %u rx %llu tx %llu drop %llu\n",
                dev->name,
                dev->mac[0], dev->mac[1], dev->mac[2],
                dev->mac[3], dev->mac[4], dev->mac[5],
                dev->irq, (unsigned int)e1000_irq_count(),
                (unsigned long long)dev->rx_packets,
                (unsigned long long)dev->tx_packets,
                (unsigned long long)dev->rx_dropped);
    }

    if (net_interface.configured) {
        char ip[16], gw[16], dns[16];
        kprintf("Net: IPv4 %s/%d gw %s dns %s (%s)\n",
                net_ip_string(net_interface.ip, ip),
                net_mask_prefix(net_interface.netmask),
                net_ip_string(net_interface.gateway, gw),
                net_ip_string(net_interface.dns, dns),
                net_interface.dhcp_bound ? "dhcp" : "static");
    } else {
        kprintf("Net: IPv4 not configured\n");
    }

    kprintf("Net: loopback 127.0.0.1/8\n");
}

void net_print_arp(void) {
    char ip[16];
    kprintf("ARP table:\n");
    for (int i = 0; i < NET_ARP_TABLE; i++) {
        if (!arp_entries[i].valid) continue;
        kprintf("  %s -> %02x:%02x:%02x:%02x:%02x:%02x age %u ms\n",
                net_ip_string(arp_entries[i].ip, ip),
                arp_entries[i].mac[0], arp_entries[i].mac[1],
                arp_entries[i].mac[2], arp_entries[i].mac[3],
                arp_entries[i].mac[4], arp_entries[i].mac[5],
                (unsigned int)(clock_ms() - arp_entries[i].age_ms));
    }
}

void net_print_sockets(void) {
    kprintf("Sockets:\n");
    for (int i = 0; i < NET_MAX_SOCKETS; i++) {
        net_socket_t* s = &sockets[i];
        if (!s->used) continue;
        kprintf("  fd %d %s port %u state %d rx %u\n",
                i + 1,
                s->type == NET_SOCK_TCP ? "tcp" : "udp",
                (unsigned int)s->local_port,
                s->tcp_state,
                (unsigned int)(s->rx_tail - s->rx_head));
    }
}
