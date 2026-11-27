/* net.h - 网络设备与协议栈对外接口 */
#ifndef SODA_NET_H
#define SODA_NET_H

#include "types.h"

#define NET_MAX_DEVICES   4
#define NET_FRAME_MAX     1600
#define NET_MAX_SOCKETS   8

#define NET_SOCK_UDP      1
#define NET_SOCK_TCP      2

#define NET_IP_ANY        0x00000000u
#define NET_IP_BROADCAST  0xFFFFFFFFu
#define NET_IP_LOOPBACK   0x7F000001u

#define NET_IP_PROTO_ICMP 1
#define NET_IP_PROTO_TCP  6
#define NET_IP_PROTO_UDP  17

typedef struct net_device net_device_t;

typedef int  (*net_send_fn)(net_device_t* dev, const uint8_t* data, uint32_t len);
typedef void (*net_poll_fn)(net_device_t* dev);

struct net_device {
    char     name[8];
    uint8_t  mac[6];
    int      irq;
    int      link_up;
    uint32_t mtu;
    void*    priv;
    net_send_fn send;
    net_poll_fn poll;
    uint64_t rx_packets;
    uint64_t tx_packets;
    uint64_t rx_dropped;
    uint64_t tx_dropped;
    uint64_t rx_errors;
};

typedef struct {
    uint32_t ip;
    uint32_t netmask;
    uint32_t gateway;
    uint32_t dns;
    int      configured;
    int      dhcp_bound;
} net_iface_t;

int           net_init(void);
int           net_ready(void);
int           net_link_up(void);
net_device_t* net_device_add(const char* name, const uint8_t* mac, int irq);
net_device_t* net_device_get(int index);
int           net_device_count(void);
void          net_receive(net_device_t* dev, const uint8_t* data, uint32_t len);
void          net_device_rx(net_device_t* dev, const uint8_t* data, uint32_t len);
void          net_poll(void);

net_iface_t* net_iface(void);
int  net_set_ip(uint32_t ip, uint32_t netmask, uint32_t gateway, uint32_t dns);
int  net_iface_configured(void);

uint16_t net_checksum(const void* data, uint32_t len);
uint32_t net_checksum_add(uint32_t sum, const void* data, uint32_t len);
uint16_t net_checksum_finish(uint32_t sum);
uint16_t net_checksum_pseudo(uint32_t src, uint32_t dst, uint8_t proto,
                             const void* data, uint32_t len);
uint32_t net_random(void);
uint32_t net_now_us(void);

int  net_send_ip(uint32_t dst_ip, uint8_t proto, const void* payload, uint32_t len);
int  net_send_ip_raw(const uint8_t dst_mac[6], uint32_t src_ip, uint32_t dst_ip,
                     uint8_t proto, const void* payload, uint32_t len);
int  net_send_udp(uint32_t src_ip, uint32_t dst_ip, uint16_t src_port,
                  uint16_t dst_port, const void* payload, uint32_t len);
int  net_send_udp_raw(const uint8_t dst_mac[6], uint32_t src_ip, uint32_t dst_ip,
                      uint16_t src_port, uint16_t dst_port,
                      const void* payload, uint32_t len);

int  net_ping(uint32_t ip, uint32_t count, uint32_t timeout_ms);
void net_print_info(void);
void net_print_arp(void);
void net_print_sockets(void);
int  net_parse_ip(const char* s, uint32_t* ip);
int  net_parse_port(const char* s, uint16_t* port);
const char* net_ip_string(uint32_t ip, char* buf);
int  net_mask_prefix(uint32_t mask);

int  net_socket(int type);
int  net_bind(int fd, uint16_t port);
int  net_connect(int fd, uint32_t ip, uint16_t port, uint32_t timeout_ms);
int  net_listen(int fd);
int  net_accept(int fd, uint32_t* ip, uint16_t* port, uint32_t timeout_ms);
int  net_send(int fd, const void* data, uint32_t len);
int  net_sendto(int fd, uint32_t ip, uint16_t port, const void* data, uint32_t len);
int  net_recv(int fd, void* data, uint32_t len, uint32_t timeout_ms);
int  net_recvfrom(int fd, void* data, uint32_t len, uint32_t* ip,
                  uint16_t* port, uint32_t timeout_ms);
int  net_close(int fd);

int  net_dhcp(void);
int  net_dns_resolve(const char* name, uint32_t* ip, uint32_t timeout_ms);

int  net_arp_lookup(uint32_t ip, uint8_t mac[6], uint32_t timeout_ms);
int  net_arp_add(uint32_t ip, const uint8_t mac[6]);
void net_arp_input(const uint8_t* data, uint32_t len);

static inline uint16_t net_htons(uint16_t v) {
    return (uint16_t)((uint16_t)(v << 8) | (uint16_t)(v >> 8));
}

static inline uint16_t net_ntohs(uint16_t v) {
    return net_htons(v);
}

static inline uint32_t net_htonl(uint32_t v) {
    return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
           ((v & 0x00FF0000u) >> 8)  | ((v & 0xFF000000u) >> 24);
}

static inline uint32_t net_ntohl(uint32_t v) {
    return net_htonl(v);
}

#endif
