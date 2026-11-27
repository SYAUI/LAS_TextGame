/* net_internal.h - 网络协议层内部接口与 socket 状态 */
#ifndef SODA_NET_INTERNAL_H
#define SODA_NET_INTERNAL_H

#include "net.h"

#define NET_UDP_SLOTS    8
#define NET_TCP_RX_SIZE  8192

#define NET_TCP_CLOSED       0
#define NET_TCP_LISTEN       1
#define NET_TCP_SYN_SENT     2
#define NET_TCP_SYN_RCVD     3
#define NET_TCP_ESTABLISHED  4
#define NET_TCP_FIN_WAIT_1   5
#define NET_TCP_FIN_WAIT_2   6
#define NET_TCP_CLOSE_WAIT   7
#define NET_TCP_LAST_ACK     8
#define NET_TCP_TIME_WAIT    9

typedef struct {
    uint32_t src_ip;
    uint16_t src_port;
    uint16_t len;
} net_udp_meta_t;

typedef struct net_socket {
    int      used;
    int      type;
    uint16_t local_port;
    uint32_t local_ip;

    uint8_t* rxbuf;
    uint32_t rx_size;
    uint32_t rx_head;
    uint32_t rx_tail;

    net_udp_meta_t udp_meta[NET_UDP_SLOTS];
    uint32_t udp_head;
    uint32_t udp_tail;

    int      tcp_state;
    uint32_t tcp_remote_ip;
    uint16_t tcp_remote_port;
    uint32_t tcp_iss;
    uint32_t tcp_snd_una;
    uint32_t tcp_snd_nxt;
    uint32_t tcp_rcv_nxt;
    uint32_t tcp_remote_wnd;
    uint32_t tcp_last_ms;
    uint8_t  tcp_retries;
    uint8_t  tcp_rx_closed;
    uint8_t  tcp_need_ack;
} net_socket_t;

void net_ip_input(const uint8_t* data, uint32_t len);
void net_icmp_input(uint32_t src_ip, uint32_t dst_ip,
                    const uint8_t* data, uint32_t len);
void net_udp_input(uint32_t src_ip, uint32_t dst_ip,
                   const uint8_t* data, uint32_t len);
void net_tcp_input(uint32_t src_ip, uint32_t dst_ip,
                   const uint8_t* data, uint32_t len);
void net_tcp_timer(void);

int  net_arp_resolve(uint32_t ip, uint8_t mac[6], uint32_t timeout_ms);
void net_arp_timer(void);

net_socket_t* net_socket_get(int fd);
net_socket_t* net_socket_find_port(uint16_t port, int type);
net_socket_t* net_socket_find_tcp(uint16_t local_port, uint32_t remote_ip,
                                  uint16_t remote_port);
net_socket_t* net_socket_find_listen(uint16_t local_port);
net_socket_t* net_socket_alloc(int type);
void net_socket_free(net_socket_t* s);
int  net_socket_first_free(void);
uint16_t net_port_alloc(void);

int  net_udp_socket_init(net_socket_t* s);
void net_udp_socket_free(net_socket_t* s);
int  net_udp_sendto(net_socket_t* s, uint32_t ip, uint16_t port,
                    const void* data, uint32_t len);
int  net_udp_recvfrom(net_socket_t* s, void* data, uint32_t len,
                      uint32_t* ip, uint16_t* port, uint32_t timeout_ms);
int  net_udp_queue(net_socket_t* s, uint32_t src_ip, uint16_t src_port,
                   const uint8_t* data, uint32_t len);

int  net_tcp_connect(net_socket_t* s, uint32_t ip, uint16_t port,
                     uint32_t timeout_ms);
int  net_tcp_listen(net_socket_t* s);
int  net_tcp_accept(net_socket_t* s, uint32_t* ip, uint16_t* port,
                    uint32_t timeout_ms);
int  net_tcp_send(net_socket_t* s, const void* data, uint32_t len,
                  uint32_t timeout_ms);
int  net_tcp_recv(net_socket_t* s, void* data, uint32_t len,
                  uint32_t timeout_ms);
void net_tcp_close(net_socket_t* s);

void net_wait_ms(uint32_t ms);
int  net_wait_event(volatile int* flag, uint32_t timeout_ms);

#endif
