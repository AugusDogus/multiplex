#ifndef MPX_FAKE_LWIP_H
#define MPX_FAKE_LWIP_H

/* The parts of raw lwIP 1.4.1 and libxenon that x360_sockets.c calls, for
 * test_sockets.c to act as the network. */
#include <stdint.h>

typedef uint16_t u16_t;
typedef int8_t err_t;
typedef struct ip_addr {
  uint32_t addr;
} ip_addr_t;
enum { ERR_OK = 0, ERR_MEM = -1, ERR_ABRT = -10, ERR_RST = -11 };

struct pbuf {
  struct pbuf *next;
  void *payload;
  u16_t tot_len, len, ref;
};
typedef enum { PBUF_TRANSPORT } pbuf_layer;
typedef enum { PBUF_RAM } pbuf_type;
struct pbuf *pbuf_alloc(pbuf_layer layer, u16_t len, pbuf_type type);
uint8_t pbuf_free(struct pbuf *p);
void pbuf_ref(struct pbuf *p);
void pbuf_cat(struct pbuf *head, struct pbuf *tail);
err_t pbuf_take(struct pbuf *p, const void *data, u16_t len);
u16_t pbuf_copy_partial(struct pbuf *p, void *out, u16_t len, u16_t offset);

struct tcp_pcb {
  void *arg;
  err_t (*recv)(void *, struct tcp_pcb *, struct pbuf *, err_t);
  void (*err)(void *, err_t);
  err_t (*connected)(void *, struct tcp_pcb *, err_t);
  u16_t room;
};
enum { TCP_WRITE_FLAG_COPY = 1 };
#define tcp_sndbuf(pcb) ((pcb)->room)
struct tcp_pcb *tcp_new(void);
void tcp_arg(struct tcp_pcb *pcb, void *arg);
void tcp_recv(struct tcp_pcb *pcb,
              err_t (*fn)(void *, struct tcp_pcb *, struct pbuf *, err_t));
void tcp_err(struct tcp_pcb *pcb, void (*fn)(void *, err_t));
err_t tcp_connect(struct tcp_pcb *pcb, ip_addr_t *ip, u16_t port,
                  err_t (*fn)(void *, struct tcp_pcb *, err_t));
err_t tcp_write(struct tcp_pcb *pcb, const void *data, u16_t len, uint8_t how);
err_t tcp_output(struct tcp_pcb *pcb);
void tcp_recved(struct tcp_pcb *pcb, u16_t len);
err_t tcp_close(struct tcp_pcb *pcb);
void tcp_abort(struct tcp_pcb *pcb);

struct udp_pcb {
  void (*recv)(void *, struct udp_pcb *, struct pbuf *, ip_addr_t *, u16_t);
  void *arg;
};
struct udp_pcb *udp_new(void);
void udp_recv(struct udp_pcb *pcb,
              void (*fn)(void *, struct udp_pcb *, struct pbuf *, ip_addr_t *,
                         u16_t),
              void *arg);
err_t udp_connect(struct udp_pcb *pcb, ip_addr_t *ip, u16_t port);
err_t udp_send(struct udp_pcb *pcb, struct pbuf *p);
void udp_remove(struct udp_pcb *pcb);

struct netif {
  ip_addr_t gw;
};
extern struct netif netif;
void network_poll(void);

uint64_t fake_timebase(void);
#define __builtin_ppc_get_timebase fake_timebase

#endif /* MPX_FAKE_LWIP_H */
