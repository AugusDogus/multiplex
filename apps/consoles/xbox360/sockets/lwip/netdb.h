#ifndef MPX_X360_LWIP_NETDB_H
#define MPX_X360_LWIP_NETDB_H

struct hostent {
  int h_length;
  char **h_addr_list;
};

/* Asks the router, which is all libxenon's DHCP tells us about. */
struct hostent *lwip_gethostbyname(const char *name);

#endif /* MPX_X360_LWIP_NETDB_H */
