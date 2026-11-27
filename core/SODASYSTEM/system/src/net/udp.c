/* udp.c - UDP 收发与数据报 socket */
#include "net.h"
#include "net_internal.h"
#include "heap.h"
#include "lib.h"

static uint16_t udp_get16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void udp_put16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

int net_udp_socket_init(net_socket_t* s) {
    if (!s) return -1;
    s->rxbuf = kmalloc((uint32_t)NET_UDP_SLOTS * NET_FRAME_MAX);
    if (!s->rxbuf) return -1;
    s->rx_size = (uint32_t)NET_UDP_SLOTS * NET_FRAME_MAX;
    s->udp_head = 0;
    s->udp_tail = 0;
    return 0;
}

void net_udp_socket_free(net_socket_t* s) {
    if (!s) return;
    if (s->rxbuf) kfree(s->rxbuf);
    s->rxbuf = 0;
}

int net_udp_queue(net_socket_t* s, uint32_t src_ip, uint16_t src_port,
                  const uint8_t* data, uint32_t len) {
    if (!s || !s->rxbuf) return -1;
    uint32_t next = (s->udp_tail + 1) % NET_UDP_SLOTS;
    if (next == s->udp_head) return -1;
    if (len > NET_FRAME_MAX) len = NET_FRAME_MAX;

    memcpy(s->rxbuf + s->udp_tail * NET_FRAME_MAX, data, len);
    s->udp_meta[s->udp_tail].src_ip = src_ip;
    s->udp_meta[s->udp_tail].src_port = src_port;
    s->udp_meta[s->udp_tail].len = (uint16_t)len;
    s->udp_tail = next;
    return 0;
}

int net_send_udp(uint32_t src_ip, uint32_t dst_ip, uint16_t src_port,
                 uint16_t dst_port, const void* payload, uint32_t len) {
    uint8_t packet[NET_FRAME_MAX];
    if (len > 1472) return -1;

    udp_put16(packet + 0, src_port);
    udp_put16(packet + 2, dst_port);
    udp_put16(packet + 4, (uint16_t)(8 + len));
    udp_put16(packet + 6, 0);
    if (len) memcpy(packet + 8, payload, len);

    uint16_t checksum = net_checksum_pseudo(src_ip, dst_ip,
                                            NET_IP_PROTO_UDP, packet, 8 + len);
    if (checksum == 0) checksum = 0xFFFF;
    udp_put16(packet + 6, checksum);

    return net_send_ip(dst_ip, NET_IP_PROTO_UDP, packet, 8 + len);
}

int net_send_udp_raw(const uint8_t dst_mac[6], uint32_t src_ip, uint32_t dst_ip,
                     uint16_t src_port, uint16_t dst_port,
                     const void* payload, uint32_t len) {
    uint8_t packet[NET_FRAME_MAX];
    if (len > 1472) return -1;

    udp_put16(packet + 0, src_port);
    udp_put16(packet + 2, dst_port);
    udp_put16(packet + 4, (uint16_t)(8 + len));
    udp_put16(packet + 6, 0);
    if (len) memcpy(packet + 8, payload, len);

    uint16_t checksum = net_checksum_pseudo(src_ip, dst_ip,
                                            NET_IP_PROTO_UDP, packet, 8 + len);
    if (checksum == 0) checksum = 0xFFFF;
    udp_put16(packet + 6, checksum);

    return net_send_ip_raw(dst_mac, src_ip, dst_ip,
                           NET_IP_PROTO_UDP, packet, 8 + len);
}

int net_udp_sendto(net_socket_t* s, uint32_t dst_ip, uint16_t dst_port,
                   const void* data, uint32_t len) {
    if (!s || s->local_port == 0) return -1;

    uint32_t src_ip = s->local_ip;
    if (src_ip == 0) {
        if ((dst_ip >> 24) == 127) src_ip = NET_IP_LOOPBACK;
        else src_ip = net_iface()->ip;
    }
    if (src_ip == 0) return -1;

    return net_send_udp(src_ip, dst_ip, s->local_port, dst_port, data, len);
}

void net_udp_input(uint32_t src_ip, uint32_t dst_ip,
                   const uint8_t* data, uint32_t len) {
    if (len < 8) return;

    uint16_t src_port = udp_get16(data + 0);
    uint16_t dst_port = udp_get16(data + 2);
    uint16_t udp_len = udp_get16(data + 4);
    if (udp_len < 8 || udp_len > len) return;

    if (udp_get16(data + 6) != 0) {
        if (net_checksum_pseudo(src_ip, dst_ip, NET_IP_PROTO_UDP,
                                data, udp_len) != 0) {
            return;
        }
    }

    net_socket_t* s = net_socket_find_port(dst_port, NET_SOCK_UDP);
    if (!s) return;

    (void)net_udp_queue(s, src_ip, src_port, data + 8, udp_len - 8);
}

int net_udp_recvfrom(net_socket_t* s, void* data, uint32_t len,
                     uint32_t* ip, uint16_t* port, uint32_t timeout_ms) {
    if (!s || !s->rxbuf) return -1;

    uint32_t waited = 0;

    for (;;) {
        net_poll();

        if (s->udp_head != s->udp_tail) {
            uint32_t index = s->udp_head;
            net_udp_meta_t* meta = &s->udp_meta[index];
            uint32_t copy = meta->len;
            if (copy > len) copy = len;

            if (copy) memcpy(data, s->rxbuf + index * NET_FRAME_MAX, copy);
            if (ip) *ip = meta->src_ip;
            if (port) *port = meta->src_port;

            s->udp_head = (s->udp_head + 1) % NET_UDP_SLOTS;
            return (int)copy;
        }

        if (waited >= timeout_ms) return -1;
        net_wait_ms(1);
        waited++;
    }
}
