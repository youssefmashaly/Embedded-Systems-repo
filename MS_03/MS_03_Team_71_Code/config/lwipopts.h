/*
 * lwipopts.h - lwIP options for team71_final (pico_cyw43_arch_lwip_sys_freertos, NO_SYS = 0).
 * Used ONLY by the FreeRTOS build. Values follow the Pico SDK FreeRTOS + lwIP configuration pattern;
 * sizes are first guesses for ONE TCP client connection: verify min-ever-free heap with the `rtos`
 * command on the bench (PENDING-HARDWARE).
 */
#ifndef LWIPOPTS_H
#define LWIPOPTS_H

/* ---- OS mode: lwIP runs its own tcpip thread on FreeRTOS ---- */
#define NO_SYS                          0
#define LWIP_SOCKET                     1      /* the CameraWiFi task uses the BSD socket API */
#define LWIP_NETCONN                    1      /* required by the socket layer */
#define LWIP_COMPAT_SOCKETS             0      /* only lwip_* names: no clash with newlib read/write/close */
#define LWIP_POSIX_SOCKETS_IO_NAMES     0
#define LWIP_TIMEVAL_PRIVATE            0      /* use newlib's struct timeval */
#define LWIP_SO_RCVTIMEO                1
#define LWIP_SO_SNDTIMEO                1
#define LWIP_TCPIP_CORE_LOCKING_INPUT   1

/* tcpip thread: priority 2 (= CameraWiFi, below every control task). Stack sizes are in BYTES here
 * (lwIP FreeRTOS port, LWIP_FREERTOS_THREAD_STACKSIZE_IS_STACKWORDS = 0), allocated from heap_4. */
#define TCPIP_THREAD_PRIO               2
#define TCPIP_THREAD_STACKSIZE          2048
#define DEFAULT_THREAD_STACKSIZE        1024
#define TCPIP_MBOX_SIZE                 8
#define DEFAULT_RAW_RECVMBOX_SIZE       8
#define DEFAULT_UDP_RECVMBOX_SIZE       8
#define DEFAULT_TCP_RECVMBOX_SIZE       8
#define DEFAULT_ACCEPTMBOX_SIZE         8

/* ---- memory ---- */
#define MEM_LIBC_MALLOC                 0
#define MEM_ALIGNMENT                   4
#define MEM_SIZE                        8000
#define MEMP_NUM_TCP_SEG                32
#define MEMP_NUM_ARP_QUEUE              10
#define MEMP_NUM_NETCONN                4
#define PBUF_POOL_SIZE                  16

/* ---- protocols ---- */
#define LWIP_ARP                        1
#define LWIP_ETHERNET                   1
#define LWIP_ICMP                       1
#define LWIP_RAW                        1
#define LWIP_IPV4                       1
#define LWIP_TCP                        1
#define LWIP_UDP                        1
#define LWIP_DNS                        0      /* laptop is addressed by IP from wifi_secrets.h */
#define LWIP_DHCP                       1
#define DHCP_DOES_ARP_CHECK             0
#define LWIP_DHCP_DOES_ACD_CHECK        0
#define LWIP_TCP_KEEPALIVE              1
#define TCP_MSS                         1460
#define TCP_WND                         (4 * TCP_MSS)
#define TCP_SND_BUF                     (4 * TCP_MSS)
#define TCP_SND_QUEUELEN                ((4 * (TCP_SND_BUF) + (TCP_MSS - 1)) / (TCP_MSS))

/* ---- netif ---- */
#define LWIP_NETIF_STATUS_CALLBACK      1
#define LWIP_NETIF_LINK_CALLBACK        1
#define LWIP_NETIF_HOSTNAME             1
#define LWIP_NETIF_TX_SINGLE_PBUF       1
#define LWIP_CHKSUM_ALGORITHM           3

/* ---- no statistics / debug output (Diagnostics is the only printer) ---- */
#define LWIP_STATS                      0
#define LWIP_STATS_DISPLAY              0
#define MEM_STATS                       0
#define SYS_STATS                       0
#define MEMP_STATS                      0
#define LINK_STATS                      0
#define LWIP_DEBUG                      0

#endif /* LWIPOPTS_H */
