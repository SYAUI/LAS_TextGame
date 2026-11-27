/* dhcp.c - DHCP 客户端 */
#include "net.h"
#include "net_internal.h"
#include "kernel.h"
#include "lib.h"

#define DHCP_SERVER_PORT 67
#define DHCP_CLIENT_PORT 68
#define DHCP_MAGIC       0x63825363u

#define DHCP_DISCOVER 1
#define DHCP_OFFER    2
#define DHCP_REQUEST  3
#define DHCP_ACK      5

typedef struct {
    uint8_t  op;
    uint8_t  htype;
    uint8_t  hlen;
    uint8_t  hops;
    uint32_t xid;
    uint16_t secs;
    uint16_t flags;
    uint32_t ciaddr;
    uint32_t yiaddr;
    uint32_t siaddr;
    uint32_t giaddr;
    uint8_t  chaddr[16];
    uint8_t  sname[64];
    uint8_t  file[128];
    uint32_t magic;
    uint8_t  options[312];
} __attribute__((packed)) dhcp_packet_t;

static uint32_t dhcp_xid;
static uint32_t dhcp_offered_ip;
static uint32_t dhcp_server_id;

static uint8_t* dhcp_add_option(uint8_t* p, uint8_t code,
                                const void* data, uint8_t len) {
    *p++ = code;
    if (code == 0 || code == 255) return p;
    *p++ = len;
    if (len && data) {
        memcpy(p, data, len);
        p += len;
    }
    return p;
}

static const uint8_t* dhcp_find_option(const uint8_t* options, uint32_t len,
                                       uint8_t code, uint8_t* out_len) {
    uint32_t i = 0;
    while (i < len) {
        uint8_t c = options[i++];
        if (c == 0) continue;
        if (c == 255) break;
        if (i >= len) break;
        uint8_t l = options[i++];
        if (i + l > len) break;
        if (c == code) {
            if (out_len) *out_len = l;
            return options + i;
        }
        i += l;
    }
    return 0;
}

static uint32_t dhcp_option_ip(const uint8_t* options, uint32_t len,
                               uint8_t code, uint32_t fallback) {
    uint8_t olen = 0;
    const uint8_t* p = dhcp_find_option(options, len, code, &olen);
    if (!p || olen != 4) return fallback;
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static dhcp_packet_t* dhcp_build(uint8_t type, const uint8_t mac[6],
                                 uint32_t requested_ip) {
    static dhcp_packet_t packet;

    memset(&packet, 0, sizeof(packet));
    packet.op = 1;
    packet.htype = 1;
    packet.hlen = 6;
    packet.hops = 0;
    packet.xid = net_htonl(dhcp_xid);
    packet.secs = 0;
    packet.flags = net_htons(0x8000);
    packet.magic = net_htonl(DHCP_MAGIC);
    memcpy(packet.chaddr, mac, 6);

    uint8_t* p = packet.options;
    uint8_t msg = type;
    p = dhcp_add_option(p, 53, &msg, 1);

    if (type == DHCP_REQUEST) {
        uint8_t ip[4];
        ip[0] = (uint8_t)(requested_ip >> 24);
        ip[1] = (uint8_t)(requested_ip >> 16);
        ip[2] = (uint8_t)(requested_ip >> 8);
        ip[3] = (uint8_t)requested_ip;
        p = dhcp_add_option(p, 50, ip, 4);

        uint8_t server[4];
        server[0] = (uint8_t)(dhcp_server_id >> 24);
        server[1] = (uint8_t)(dhcp_server_id >> 16);
        server[2] = (uint8_t)(dhcp_server_id >> 8);
        server[3] = (uint8_t)dhcp_server_id;
        p = dhcp_add_option(p, 54, server, 4);
    }

    uint8_t params[4] = { 1, 3, 6, 15 };
    p = dhcp_add_option(p, 55, params, sizeof(params));

    uint8_t client[7];
    client[0] = 1;
    memcpy(client + 1, mac, 6);
    p = dhcp_add_option(p, 61, client, sizeof(client));

    static const char hostname[] = "soda";
    p = dhcp_add_option(p, 12, hostname, (uint8_t)(sizeof(hostname) - 1));

    *p++ = 255;
    return &packet;
}

static int dhcp_send(dhcp_packet_t* packet) {
    static const uint8_t broadcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

    return net_send_udp_raw(broadcast, 0, NET_IP_BROADCAST,
                            DHCP_CLIENT_PORT, DHCP_SERVER_PORT,
                            packet, sizeof(dhcp_packet_t));
}

static int dhcp_wait(int fd, uint8_t want_type, uint32_t timeout_ms,
                     dhcp_packet_t* out, uint32_t* out_len) {
    uint32_t waited = 0;

    while (waited < timeout_ms) {
        uint32_t src_ip = 0;
        uint16_t src_port = 0;
        int n = net_recvfrom(fd, out, sizeof(*out), &src_ip, &src_port, 100);

        if (n >= 240 && out->op == 2 && net_ntohl(out->xid) == dhcp_xid) {
            uint8_t olen = 0;
            const uint8_t* msg = dhcp_find_option(out->options,
                                                  (uint32_t)n - 240, 53, &olen);
            if (msg && olen == 1 && msg[0] == want_type) {
                uint32_t server = dhcp_option_ip(out->options,
                                                 (uint32_t)n - 240, 54, 0);
                if (server) dhcp_server_id = server;
                if (out_len) *out_len = (uint32_t)n;
                return 0;
            }
        }

        waited += 100;
        net_poll();
    }

    return -1;
}

int net_dhcp(void) {
    if (!net_ready() || !net_link_up()) return -1;
    if (!net_iface_configured()) dhcp_server_id = 0;

    net_device_t* dev = net_device_get(0);
    if (!dev) return -1;

    int fd = net_socket(NET_SOCK_UDP);
    if (fd < 0) return -2;
    if (net_bind(fd, DHCP_CLIENT_PORT) != 0) {
        net_close(fd);
        return -3;
    }

    dhcp_xid = net_random();
    dhcp_offered_ip = 0;
    dhcp_server_id = 0;

    dhcp_packet_t packet;
    int result = -1;

    for (int attempt = 0; attempt < 3 && result != 0; attempt++) {
        dhcp_packet_t* discover = dhcp_build(DHCP_DISCOVER, dev->mac, 0);
        if (dhcp_send(discover) != 0) continue;

        if (dhcp_wait(fd, DHCP_OFFER, 600, &packet, 0) != 0) continue;

        dhcp_offered_ip = net_ntohl(packet.yiaddr);
        if (dhcp_offered_ip == 0) continue;
        if (dhcp_server_id == 0) {
            dhcp_server_id = net_ntohl(packet.siaddr);
        }

        dhcp_packet_t* request = dhcp_build(DHCP_REQUEST, dev->mac,
                                            dhcp_offered_ip);
        if (dhcp_send(request) != 0) continue;

        uint32_t ack_len = 0;
        if (dhcp_wait(fd, DHCP_ACK, 1000, &packet, &ack_len) != 0) continue;

        uint32_t ip = net_ntohl(packet.yiaddr);
        if (ip == 0) ip = dhcp_offered_ip;

        uint32_t option_len = (ack_len > 240) ? (ack_len - 240) : 0;
        uint32_t mask = dhcp_option_ip(packet.options, option_len, 1, 0xFFFFFF00u);
        uint32_t gw = dhcp_option_ip(packet.options, option_len, 3, 0);
        uint32_t dns = dhcp_option_ip(packet.options, option_len, 6, 0);

        net_set_ip(ip, mask, gw, dns);
        net_iface()->dhcp_bound = 1;
        result = 0;
    }

    net_close(fd);
    return result;
}
