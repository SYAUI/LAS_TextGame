/* tcp.c - 最小 TCP 状态机、停等收发与 socket 接口 */
#include "net.h"
#include "net_internal.h"
#include "clock.h"
#include "lib.h"

#define TCP_FIN   0x01
#define TCP_SYN   0x02
#define TCP_RST   0x04
#define TCP_PSH   0x08
#define TCP_ACK   0x10

#define TCP_HDR_LEN  20
#define TCP_MSS      1460
#define TCP_RX_WINDOW NET_TCP_RX_SIZE

static uint16_t tcp_get16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t tcp_get32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void tcp_put16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void tcp_put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static int seq_lt(uint32_t a, uint32_t b) {
    return (int32_t)(a - b) < 0;
}

static int seq_leq(uint32_t a, uint32_t b) {
    return (int32_t)(a - b) <= 0;
}

static uint32_t tcp_src_ip(net_socket_t* s) {
    if ((s->tcp_remote_ip >> 24) == 127) return NET_IP_LOOPBACK;
    if (s->local_ip) return s->local_ip;
    return net_iface()->ip;
}

static uint16_t tcp_window(net_socket_t* s) {
    uint32_t buffered = s->rx_tail - s->rx_head;
    uint32_t free_space = (buffered < s->rx_size) ? (s->rx_size - buffered) : 0;
    if (free_space > 65535) free_space = 65535;
    return (uint16_t)free_space;
}

static int tcp_send_segment(net_socket_t* s, uint32_t seq, uint32_t ack,
                            uint8_t flags, const void* data, uint32_t len) {
    uint8_t packet[NET_FRAME_MAX];
    if (!s || len > TCP_MSS) return -1;

    memset(packet, 0, TCP_HDR_LEN);
    tcp_put16(packet + 0, s->local_port);
    tcp_put16(packet + 2, s->tcp_remote_port);
    tcp_put32(packet + 4, seq);
    tcp_put32(packet + 8, ack);
    packet[12] = (uint8_t)(5u << 4);
    packet[13] = flags;
    tcp_put16(packet + 14, tcp_window(s));
    tcp_put16(packet + 16, 0);
    tcp_put16(packet + 18, 0);

    if (len) memcpy(packet + TCP_HDR_LEN, data, len);

    uint16_t checksum = net_checksum_pseudo(tcp_src_ip(s), s->tcp_remote_ip,
                                            NET_IP_PROTO_TCP, packet,
                                            TCP_HDR_LEN + len);
    tcp_put16(packet + 16, checksum);

    return net_send_ip(s->tcp_remote_ip, NET_IP_PROTO_TCP,
                       packet, TCP_HDR_LEN + len);
}

static void tcp_send_ack(net_socket_t* s) {
    (void)tcp_send_segment(s, s->tcp_snd_nxt, s->tcp_rcv_nxt, TCP_ACK, 0, 0);
}

static void tcp_established_input(net_socket_t* s, uint32_t seq, uint32_t ack,
                                  uint8_t flags, uint16_t wnd,
                                  const uint8_t* payload, uint32_t len) {
    if (flags & TCP_RST) {
        s->tcp_state = NET_TCP_CLOSED;
        s->tcp_rx_closed = 1;
        return;
    }

    if (flags & TCP_ACK) {
        if (seq_lt(s->tcp_snd_una, ack) && seq_leq(ack, s->tcp_snd_nxt)) {
            s->tcp_snd_una = ack;
        }
        s->tcp_remote_wnd = wnd;
    }

    if (len > 0) {
        if (seq == s->tcp_rcv_nxt) {
            uint32_t buffered = s->rx_tail - s->rx_head;
            uint32_t space = (buffered < s->rx_size) ? (s->rx_size - buffered) : 0;
            uint32_t copy = (len < space) ? len : space;

            for (uint32_t i = 0; i < copy; i++) {
                s->rxbuf[(s->rx_tail + i) % s->rx_size] = payload[i];
            }
            s->rx_tail += copy;
            s->tcp_rcv_nxt += copy;
        }

        tcp_send_ack(s);
    }

    if (flags & TCP_FIN) {
        if (seq + len == s->tcp_rcv_nxt) {
            s->tcp_rcv_nxt++;
            s->tcp_rx_closed = 1;
            tcp_send_ack(s);

            if (s->tcp_state == NET_TCP_FIN_WAIT_1 ||
                s->tcp_state == NET_TCP_FIN_WAIT_2) {
                s->tcp_state = NET_TCP_TIME_WAIT;
            } else if (s->tcp_state == NET_TCP_ESTABLISHED) {
                s->tcp_state = NET_TCP_CLOSE_WAIT;
            }
        } else {
            tcp_send_ack(s);
        }
    }
}

void net_tcp_input(uint32_t src_ip, uint32_t dst_ip,
                   const uint8_t* data, uint32_t len) {
    if (!data || len < TCP_HDR_LEN) return;

    uint32_t offset = (uint32_t)(data[12] >> 4) * 4;
    if (offset < TCP_HDR_LEN || offset > len) return;

    if (net_checksum_pseudo(src_ip, dst_ip, NET_IP_PROTO_TCP, data, len) != 0) {
        return;
    }

    uint16_t src_port = tcp_get16(data + 0);
    uint16_t dst_port = tcp_get16(data + 2);
    uint32_t seq = tcp_get32(data + 4);
    uint32_t ack = tcp_get32(data + 8);
    uint8_t flags = data[13];
    uint16_t wnd = tcp_get16(data + 14);
    const uint8_t* payload = data + offset;
    uint32_t payload_len = len - offset;

    net_socket_t* s = net_socket_find_tcp(dst_port, src_ip, src_port);
    if (!s && (flags & TCP_SYN) && !(flags & TCP_ACK)) {
        s = net_socket_find_listen(dst_port);
    }
    if (!s) return;

    if (s->tcp_state == NET_TCP_LISTEN) {
        if (!(flags & TCP_SYN) || (flags & TCP_ACK)) return;

        s->tcp_remote_ip = src_ip;
        s->tcp_remote_port = src_port;
        s->tcp_iss = net_random();
        s->tcp_snd_una = s->tcp_iss;
        s->tcp_snd_nxt = s->tcp_iss + 1;
        s->tcp_rcv_nxt = seq + 1;
        s->tcp_remote_wnd = wnd;
        s->tcp_rx_closed = 0;
        s->tcp_state = NET_TCP_SYN_RCVD;

        (void)tcp_send_segment(s, s->tcp_iss, s->tcp_rcv_nxt,
                               TCP_SYN | TCP_ACK, 0, 0);
        return;
    }

    if (s->tcp_state == NET_TCP_SYN_SENT) {
        if (flags & TCP_RST) {
            s->tcp_state = NET_TCP_CLOSED;
            s->tcp_rx_closed = 1;
            return;
        }
        if ((flags & TCP_SYN) && (flags & TCP_ACK) && ack == s->tcp_snd_nxt) {
            s->tcp_rcv_nxt = seq + 1;
            s->tcp_snd_una = ack;
            s->tcp_remote_wnd = wnd;
            s->tcp_state = NET_TCP_ESTABLISHED;
            tcp_send_ack(s);
        }
        return;
    }

    if (s->tcp_state == NET_TCP_SYN_RCVD) {
        if (flags & TCP_RST) {
            s->tcp_state = NET_TCP_CLOSED;
            s->tcp_rx_closed = 1;
            return;
        }
        if ((flags & TCP_SYN) && !(flags & TCP_ACK)) {
            (void)tcp_send_segment(s, s->tcp_iss, s->tcp_rcv_nxt,
                                   TCP_SYN | TCP_ACK, 0, 0);
            return;
        }
        if (!(flags & TCP_ACK) || ack != s->tcp_snd_nxt) return;

        s->tcp_snd_una = ack;
        s->tcp_state = NET_TCP_ESTABLISHED;
        tcp_established_input(s, seq, ack, flags, wnd, payload, payload_len);
        return;
    }

    if (s->tcp_state == NET_TCP_ESTABLISHED ||
        s->tcp_state == NET_TCP_CLOSE_WAIT ||
        s->tcp_state == NET_TCP_FIN_WAIT_1 ||
        s->tcp_state == NET_TCP_FIN_WAIT_2) {
        tcp_established_input(s, seq, ack, flags, wnd, payload, payload_len);
    }
}

int net_tcp_connect(net_socket_t* s, uint32_t ip, uint16_t port,
                    uint32_t timeout_ms) {
    if (!s || s->tcp_state != NET_TCP_CLOSED) return -1;
    if (timeout_ms == 0) timeout_ms = 3000;

    s->tcp_remote_ip = ip;
    s->tcp_remote_port = port;
    s->tcp_iss = net_random();
    s->tcp_snd_una = s->tcp_iss;
    s->tcp_snd_nxt = s->tcp_iss + 1;
    s->tcp_rcv_nxt = 0;
    s->rx_head = 0;
    s->rx_tail = 0;
    s->tcp_rx_closed = 0;
    s->tcp_state = NET_TCP_SYN_SENT;

    uint32_t wait_slice = timeout_ms / 3;
    if (wait_slice < 100) wait_slice = 100;

    for (int attempt = 0; attempt < 3; attempt++) {
        (void)tcp_send_segment(s, s->tcp_iss, 0, TCP_SYN, 0, 0);

        uint32_t waited = 0;
        while (waited < wait_slice) {
            net_poll();
            if (s->tcp_state == NET_TCP_ESTABLISHED) return 0;
            if (s->tcp_state == NET_TCP_CLOSED) return -1;
            net_wait_ms(1);
            waited++;
        }
    }

    s->tcp_state = NET_TCP_CLOSED;
    return -1;
}

int net_tcp_listen(net_socket_t* s) {
    if (!s || s->local_port == 0) return -1;
    s->tcp_remote_ip = 0;
    s->tcp_remote_port = 0;
    s->rx_head = 0;
    s->rx_tail = 0;
    s->tcp_rx_closed = 0;
    s->tcp_state = NET_TCP_LISTEN;
    return 0;
}

int net_tcp_accept(net_socket_t* s, uint32_t* ip, uint16_t* port,
                   uint32_t timeout_ms) {
    if (!s) return -1;
    if (s->tcp_state != NET_TCP_LISTEN &&
        s->tcp_state != NET_TCP_ESTABLISHED) {
        return -1;
    }
    if (timeout_ms == 0) timeout_ms = 10000;

    uint32_t waited = 0;
    while (s->tcp_state != NET_TCP_ESTABLISHED &&
           s->tcp_state != NET_TCP_CLOSED) {
        net_poll();
        if (s->tcp_state == NET_TCP_ESTABLISHED) break;
        if (waited >= timeout_ms) return -1;
        net_wait_ms(1);
        waited++;
    }
    if (s->tcp_state != NET_TCP_ESTABLISHED) return -1;

    if (ip) *ip = s->tcp_remote_ip;
    if (port) *port = s->tcp_remote_port;
    return 0;
}

int net_tcp_send(net_socket_t* s, const void* data, uint32_t len,
                 uint32_t timeout_ms) {
    if (!s || (!data && len)) return -1;
    if (s->tcp_state != NET_TCP_ESTABLISHED &&
        s->tcp_state != NET_TCP_CLOSE_WAIT) {
        return -1;
    }
    if (len == 0) return 0;

    const uint8_t* p = (const uint8_t*)data;
    uint32_t sent = 0;

    while (sent < len) {
        uint32_t chunk = len - sent;
        if (chunk > TCP_MSS) chunk = TCP_MSS;

        uint32_t seq = s->tcp_snd_nxt;
        s->tcp_snd_nxt = seq + chunk;

        int acked = 0;
        for (int attempt = 0; attempt < 4 && !acked; attempt++) {
            (void)tcp_send_segment(s, seq, s->tcp_rcv_nxt,
                                   TCP_ACK | TCP_PSH, p + sent, chunk);

            uint32_t waited = 0;
            uint32_t limit = timeout_ms ? timeout_ms : 1000;
            while (waited < limit) {
                net_poll();
                if (seq_leq(seq + chunk, s->tcp_snd_una)) {
                    acked = 1;
                    break;
                }
                if (s->tcp_state == NET_TCP_CLOSED) return -1;
                net_wait_ms(1);
                waited++;
            }
        }

        if (!acked) return sent ? (int)sent : -1;
        sent += chunk;
    }

    return (int)sent;
}

int net_tcp_recv(net_socket_t* s, void* data, uint32_t len,
                 uint32_t timeout_ms) {
    if (!s || !data) return -1;
    if (timeout_ms == 0) timeout_ms = 1000;

    uint32_t waited = 0;

    for (;;) {
        net_poll();

        uint32_t buffered = s->rx_tail - s->rx_head;
        if (buffered > 0) {
            uint32_t copy = (buffered < len) ? buffered : len;
            for (uint32_t i = 0; i < copy; i++) {
                ((uint8_t*)data)[i] = s->rxbuf[(s->rx_head + i) % s->rx_size];
            }
            s->rx_head += copy;
            return (int)copy;
        }

        if (s->tcp_rx_closed) return 0;
        if (s->tcp_state == NET_TCP_CLOSED) return 0;
        if (waited >= timeout_ms) return -1;

        net_wait_ms(1);
        waited++;
    }
}

void net_tcp_close(net_socket_t* s) {
    if (!s) return;

    if (s->tcp_state == NET_TCP_ESTABLISHED) {
        (void)tcp_send_segment(s, s->tcp_snd_nxt, s->tcp_rcv_nxt,
                               TCP_FIN | TCP_ACK, 0, 0);
        s->tcp_snd_nxt++;
        s->tcp_state = NET_TCP_FIN_WAIT_1;

        for (uint32_t i = 0; i < 300; i++) {
            net_poll();
            if (s->tcp_state == NET_TCP_CLOSED ||
                s->tcp_state == NET_TCP_TIME_WAIT) break;
            if (seq_leq(s->tcp_snd_nxt, s->tcp_snd_una)) break;
            net_wait_ms(1);
        }
    } else if (s->tcp_state == NET_TCP_CLOSE_WAIT) {
        (void)tcp_send_segment(s, s->tcp_snd_nxt, s->tcp_rcv_nxt,
                               TCP_FIN | TCP_ACK, 0, 0);
        s->tcp_snd_nxt++;
        s->tcp_state = NET_TCP_LAST_ACK;
    }

    s->tcp_state = NET_TCP_CLOSED;
    s->tcp_rx_closed = 1;
}

void net_tcp_timer(void) {
}
