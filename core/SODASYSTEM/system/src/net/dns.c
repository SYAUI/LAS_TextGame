/* dns.c - 基础 DNS A 记录解析 */
#include "net.h"
#include "net_internal.h"
#include "lib.h"

static uint16_t dns_get16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t dns_get32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void dns_put16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static int dns_skip_name(const uint8_t* msg, uint32_t len, uint32_t* offset) {
    uint32_t pos = *offset;

    while (pos < len) {
        uint8_t label = msg[pos++];
        if (label == 0) {
            *offset = pos;
            return 0;
        }
        if ((label & 0xC0) == 0xC0) {
            if (pos >= len) return -1;
            *offset = pos + 1;
            return 0;
        }
        if (label > 63 || pos + label > len) return -1;
        pos += label;
    }

    return -1;
}

static int dns_build_query(const char* name, uint16_t id, uint8_t* query,
                           uint32_t* query_len) {
    if (!name || !*name) return -1;

    memset(query, 0, 12);
    dns_put16(query + 0, id);
    dns_put16(query + 2, 0x0100);
    dns_put16(query + 4, 1);

    uint32_t offset = 12;
    const char* p = name;

    while (*p) {
        const char* dot = p;
        while (*dot && *dot != '.') dot++;
        uint32_t label_len = (uint32_t)(dot - p);
        if (label_len == 0 || label_len > 63) return -1;
        if (offset + 1 + label_len >= 512) return -1;

        query[offset++] = (uint8_t)label_len;
        memcpy(query + offset, p, label_len);
        offset += label_len;

        if (*dot == '.') p = dot + 1;
        else p = dot;
    }

    if (offset + 5 >= 512) return -1;
    query[offset++] = 0;
    dns_put16(query + offset, 1);
    offset += 2;
    dns_put16(query + offset, 1);
    offset += 2;

    *query_len = offset;
    return 0;
}

static int dns_parse_response(const uint8_t* response, uint32_t len,
                              uint16_t id, uint32_t* ip) {
    if (len < 12) return -1;
    if (dns_get16(response) != id) return -1;

    uint16_t questions = dns_get16(response + 4);
    uint16_t answers = dns_get16(response + 6);

    uint32_t offset = 12;
    for (uint16_t i = 0; i < questions; i++) {
        if (dns_skip_name(response, len, &offset) != 0) return -1;
        if (offset + 4 > len) return -1;
        offset += 4;
    }

    for (uint16_t i = 0; i < answers; i++) {
        if (dns_skip_name(response, len, &offset) != 0) return -1;
        if (offset + 10 > len) return -1;

        uint16_t type = dns_get16(response + offset);
        uint16_t class_code = dns_get16(response + offset + 2);
        uint16_t rdlen = dns_get16(response + offset + 8);
        offset += 10;
        if (offset + rdlen > len) return -1;

        if (type == 1 && class_code == 1 && rdlen == 4) {
            *ip = dns_get32(response + offset);
            return 0;
        }

        offset += rdlen;
    }

    return -1;
}

int net_dns_resolve(const char* name, uint32_t* ip, uint32_t timeout_ms) {
    if (!name || !ip || !net_iface_configured()) return -1;
    if (net_iface()->dns == 0) return -1;
    if (timeout_ms == 0) timeout_ms = 2000;

    int fd = net_socket(NET_SOCK_UDP);
    if (fd < 0) return -1;

    uint16_t id = (uint16_t)(net_random() & 0xFFFF);
    uint8_t query[512];
    uint32_t query_len = 0;

    if (dns_build_query(name, id, query, &query_len) != 0) {
        net_close(fd);
        return -1;
    }

    uint8_t response[512];
    int result = -1;

    for (int attempt = 0; attempt < 2 && result != 0; attempt++) {
        if (net_sendto(fd, net_iface()->dns, 53, query, query_len) != 0) {
            break;
        }

        uint32_t waited = 0;
        while (waited < timeout_ms) {
            uint32_t src_ip = 0;
            uint16_t src_port = 0;
            int n = net_recvfrom(fd, response, sizeof(response),
                                 &src_ip, &src_port, 200);
            if (n >= 12) {
                if (dns_parse_response(response, (uint32_t)n, id, ip) == 0) {
                    result = 0;
                    break;
                }
            }
            waited += 200;
        }
    }

    net_close(fd);
    return result;
}
