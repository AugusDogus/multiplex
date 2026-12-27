/* x360_sockets.c against a pretend network. */
#include "../sockets/lwip/netdb.h"
#include "../sockets/lwip/sockets.h"
#include "fake_lwip.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);                     \
      exit(1);                                                                 \
    }                                                                          \
  } while (0)

struct netif netif = {{0x0a000001u}};
static struct tcp_pcb g_pcb;
static struct udp_pcb g_udp;
static int g_live_pbufs, g_acked, g_closed, g_aborted;
static uint8_t g_sent[64];
static size_t g_sent_len;
static err_t g_close_result;
static void (*g_on_poll)(void);
/* DNS: replies are made from the query just sent. */
static uint8_t g_query[300];
static size_t g_query_len;
static int g_queries;

uint64_t fake_timebase(void) {
  static uint64_t t = 0x1234u;
  return t += 0x101u;
}
struct pbuf *pbuf_alloc(pbuf_layer layer, u16_t len, pbuf_type type) {
  (void)layer;
  (void)type;
  struct pbuf *p = calloc(1u, sizeof(*p) + len);
  CHECK(p != NULL);
  *p = (struct pbuf){NULL, p + 1, len, len, 1u};
  g_live_pbufs++;
  return p;
}
uint8_t pbuf_free(struct pbuf *p) {
  uint8_t n = 0u;
  while (p != NULL) {
    CHECK(p->ref > 0u);
    if (--p->ref > 0u) {
      break;
    }
    struct pbuf *next = p->next;
    free(p);
    g_live_pbufs--;
    n++;
    p = next;
  }
  return n;
}
void pbuf_ref(struct pbuf *p) { p->ref++; }
void pbuf_cat(struct pbuf *head, struct pbuf *tail) {
  while (head->next != NULL) {
    head = head->next;
  }
  head->next = tail;
}
err_t pbuf_take(struct pbuf *p, const void *data, u16_t len) {
  memcpy(p->payload, data, len);
  return ERR_OK;
}
u16_t pbuf_copy_partial(struct pbuf *p, void *out, u16_t len, u16_t offset) {
  u16_t n = (u16_t)(p->len - offset) < len ? (u16_t)(p->len - offset) : len;
  memcpy(out, (uint8_t *)p->payload + offset, n);
  return n;
}
struct tcp_pcb *tcp_new(void) {
  g_pcb = (struct tcp_pcb){.room = 10u};
  return &g_pcb;
}
void tcp_arg(struct tcp_pcb *pcb, void *arg) { pcb->arg = arg; }
void tcp_recv(struct tcp_pcb *pcb,
              err_t (*fn)(void *, struct tcp_pcb *, struct pbuf *, err_t)) {
  pcb->recv = fn;
}
void tcp_err(struct tcp_pcb *pcb, void (*fn)(void *, err_t)) { pcb->err = fn; }
err_t tcp_connect(struct tcp_pcb *pcb, ip_addr_t *ip, u16_t port,
                  err_t (*fn)(void *, struct tcp_pcb *, err_t)) {
  CHECK(ip->addr == 0x0a000005u && port == 32400u);
  pcb->connected = fn;
  return ERR_OK;
}
err_t tcp_write(struct tcp_pcb *pcb, const void *data, u16_t len, uint8_t how) {
  CHECK(how == TCP_WRITE_FLAG_COPY && len <= pcb->room);
  memcpy(g_sent + g_sent_len, data, len);
  g_sent_len += len;
  pcb->room = (u16_t)(pcb->room - len);
  return ERR_OK;
}
err_t tcp_output(struct tcp_pcb *pcb) {
  (void)pcb;
  return ERR_OK;
}
void tcp_recved(struct tcp_pcb *pcb, u16_t len) {
  (void)pcb;
  g_acked += len;
}
err_t tcp_close(struct tcp_pcb *pcb) {
  CHECK(pcb->recv == NULL && pcb->err == NULL);
  g_closed++;
  return g_close_result;
}
void tcp_abort(struct tcp_pcb *pcb) {
  (void)pcb;
  g_aborted++;
}
struct udp_pcb *udp_new(void) { return &g_udp; }
void udp_recv(struct udp_pcb *pcb,
              void (*fn)(void *, struct udp_pcb *, struct pbuf *, ip_addr_t *,
                         u16_t),
              void *arg) {
  pcb->recv = fn;
  pcb->arg = arg;
}
err_t udp_connect(struct udp_pcb *pcb, ip_addr_t *ip, u16_t port) {
  (void)pcb;
  CHECK(ip->addr == netif.gw.addr && port == 53u);
  return ERR_OK;
}
err_t udp_send(struct udp_pcb *pcb, struct pbuf *p) {
  (void)pcb;
  g_query_len = p->len;
  memcpy(g_query, p->payload, p->len);
  g_queries++;
  return ERR_OK;
}
void udp_remove(struct udp_pcb *pcb) { pcb->recv = NULL; }
void network_poll(void) {
  if (g_on_poll != NULL) {
    g_on_poll();
  }
}

static void arrive(const char *text) {
  struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)strlen(text), PBUF_RAM);
  memcpy(p->payload, text, strlen(text));
  CHECK(g_pcb.recv(g_pcb.arg, &g_pcb, p, ERR_OK) == ERR_OK);
}
static void answer_connect(void) {
  g_on_poll = NULL;
  CHECK(g_pcb.connected(g_pcb.arg, &g_pcb, ERR_OK) == ERR_OK);
}
static void refuse_connect(void) {
  g_on_poll = NULL;
  g_pcb.err(g_pcb.arg, ERR_RST);
}
static int wait_for(int fd, bool writing, int ms) {
  fd_set set;
  FD_ZERO(&set);
  FD_SET(fd, &set);
  struct timeval tv = {0, ms * 1000};
  int n = lwip_select(fd + 1, writing ? NULL : &set, writing ? &set : NULL,
                      NULL, &tv);
  CHECK(n == (FD_ISSET(fd, &set) ? 1 : 0));
  return n;
}
static int socket_error(int fd) {
  int error = -1;
  socklen_t len = sizeof(error);
  CHECK(lwip_getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) == 0);
  return error;
}
static int open_socket(void) {
  const struct sockaddr_in to = {
      AF_INET, htons(32400u), {0x0a000005u}, {0}};
  int fd = lwip_socket(AF_INET, SOCK_STREAM, 0), on = 1;
  CHECK(fd >= 0 && lwip_ioctl(fd, (int)FIONBIO, &on) == 0);
  errno = 0;
  CHECK(lwip_connect(fd, (const struct sockaddr *)&to, sizeof(to)) == -1 &&
        errno == EINPROGRESS);
  return fd;
}

static void test_stream(void) {
  int fd = open_socket();
  CHECK(wait_for(fd, true, 2) == 0);
  g_on_poll = answer_connect;
  CHECK(wait_for(fd, true, 1000) == 1 && socket_error(fd) == 0);

  /* Only what lwIP has room for, then a pause until it is acknowledged. */
  CHECK(lwip_send(fd, "GET / HTTP/1.1", 14, 0) == 10);
  errno = 0;
  CHECK(lwip_send(fd, "/1.1", 4, 0) == -1 && errno == EWOULDBLOCK);
  CHECK(wait_for(fd, true, 2) == 0);
  g_pcb.room = 10u;
  CHECK(wait_for(fd, true, 2) == 1 && lwip_send(fd, "/1.1", 4, 0) == 4);
  CHECK(g_sent_len == 14u && memcmp(g_sent, "GET / HTTP/1.1", 14u) == 0);

  char out[16] = {0};
  errno = 0;
  CHECK(lwip_recv(fd, out, 4, 0) == -1 && errno == EWOULDBLOCK);
  arrive("abc");
  arrive("defgh");
  arrive("ij");
  CHECK(wait_for(fd, false, 2) == 1);
  CHECK(lwip_recv(fd, out, 2, 0) == 2 && memcmp(out, "ab", 2u) == 0);
  CHECK(lwip_recv(fd, out, 4, 0) == 4 && memcmp(out, "cdef", 4u) == 0);
  CHECK(g_acked == 6);
  CHECK(lwip_recv(fd, out, 16, 0) == 4 && memcmp(out, "ghij", 4u) == 0);
  CHECK(g_acked == 10 && g_live_pbufs == 0);

  /* What came before the end is still there after it. */
  arrive("z");
  CHECK(g_pcb.recv(g_pcb.arg, &g_pcb, NULL, ERR_OK) == ERR_OK);
  CHECK(lwip_recv(fd, out, 16, 0) == 1 && lwip_recv(fd, out, 16, 0) == 0);
  arrive("unread");
  g_close_result = ERR_MEM;
  CHECK(lwip_close(fd) == 0 && g_closed == 1 && g_aborted == 1);
  CHECK(g_live_pbufs == 0 && lwip_close(fd) == -1);
}

static void test_refused(void) {
  int fd = open_socket();
  g_on_poll = refuse_connect;
  CHECK(wait_for(fd, true, 1000) == 1 && socket_error(fd) == ECONNREFUSED);
  CHECK(lwip_send(fd, "x", 1, 0) == -1 && errno == ECONNREFUSED);
  /* lwIP has let go of the connection already. */
  g_closed = 0;
  CHECK(lwip_close(fd) == 0 && g_closed == 0);
}

static void reply(const uint8_t *tail, size_t len, uint8_t answers,
                  uint8_t id_change) {
  struct pbuf *p =
      pbuf_alloc(PBUF_TRANSPORT, (u16_t)(g_query_len + len), PBUF_RAM);
  uint8_t *d = p->payload;
  memcpy(d, g_query, g_query_len);
  memcpy(d + g_query_len, tail, len);
  d[0] ^= id_change;
  d[2] = 0x81u;
  d[3] = 0x80u;
  d[7] = answers;
  ip_addr_t from = netif.gw;
  g_udp.recv(g_udp.arg, &g_udp, p, &from, 53u);
}
/* An alias, then the address of what it stands for. */
static const uint8_t g_answers[] = {
    0xc0, 12, 0, 5, 0, 1, 0, 0, 0, 60, 0, 4, 1, 'x', 0xc0, 16,
    0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 203, 0, 113, 7};
static void answer_dns(void) {
  /* The first reply belongs to somebody else's question. */
  reply(g_answers, sizeof(g_answers), 2u, g_queries == 1 ? 1u : 0u);
}
static void cut_dns_short(void) { reply(g_answers, 20u, 2u, 0u); }

static void test_dns(void) {
  g_queries = 0;
  g_on_poll = answer_dns;
  const struct hostent *h = lwip_gethostbyname("plex.tv");
  static const uint8_t question[] = {4,   'p', 'l', 'e', 'x', 2, 't',
                                     'v', 0,   0,   1,   0,   1};
  static const uint8_t address[] = {203, 0, 113, 7};
  CHECK(h != NULL && h->h_length == 4 && g_queries == 2);
  CHECK(memcmp(h->h_addr_list[0], address, 4u) == 0);
  CHECK(g_query_len == 12u + sizeof(question) &&
        memcmp(g_query + 12, question, sizeof(question)) == 0);
  g_on_poll = cut_dns_short;
  CHECK(lwip_gethostbyname("plex.tv") == NULL);
  CHECK(lwip_gethostbyname("two..dots") == NULL);
  CHECK(g_live_pbufs == 0);
}

int main(void) {
  test_stream();
  test_refused();
  test_dns();
  puts("PASS: Xbox 360 sockets and DNS over raw lwIP");
  return 0;
}
