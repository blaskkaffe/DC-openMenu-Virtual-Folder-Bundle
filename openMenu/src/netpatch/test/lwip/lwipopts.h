#pragma once
#define NO_SYS 1
#define LWIP_SOCKET 0
#define LWIP_NETCONN 0
#define SYS_LIGHTWEIGHT_PROT 0
#define MEM_ALIGNMENT 8
#define MEM_SIZE (512 * 1024)
#define MEMP_NUM_TCP_SEG 128
#define PBUF_POOL_SIZE 128
#define TCP_MSS 1460
#define TCP_WND (8 * TCP_MSS)
#define TCP_SND_BUF (8 * TCP_MSS)
#define TCP_SND_QUEUELEN 64
#define LWIP_DHCP 1
#define LWIP_DNS 1
#define PPP_SUPPORT 1
#define PPPOS_SUPPORT 1
#define PPP_SERVER 1
#define PAP_SUPPORT 1
#define PPP_IPV4_SUPPORT 1
#define PPP_IPV6_SUPPORT 0
#define VJ_SUPPORT 1 /* asked for, so that the bridge has to turn it down */
#define LCP_ECHOINTERVAL 1
#define LWIP_NETIF_STATUS_CALLBACK 0
#define LWIP_CHKSUM_ALGORITHM 2
#define MEMP_NUM_SYS_TIMEOUT 24
#define CHECKSUM_CHECK_IP 1
#define CHECKSUM_CHECK_UDP 1
#define CHECKSUM_CHECK_TCP 1
