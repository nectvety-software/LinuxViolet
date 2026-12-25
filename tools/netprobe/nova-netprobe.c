/* nova-netprobe - privileged network probe daemon for the NetProbe QEAPP.
 *
 * QEAPP modules are freestanding and can only reach the host through the
 * runtime's ABI v9 TCP/UDP table, so every kernel surface they need
 * (AF_PACKET capture, nl80211 wireless audit, raw HCI BLE scanning) lives
 * here: a root daemon listening on 127.0.0.1:19540 with a small line
 * protocol.
 *
 *   nova-netprobe [--port N]          serve until killed
 *   nova-netprobe -x "CAP STAT" ...   run commands, print replies, exit
 *
 * Replies are text lines terminated by a final "--END" line.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/genetlink.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <linux/netlink.h>
#include <linux/nl80211.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif
#define BTPROTO_HCI 1
#define HCI_CHANNEL_RAW 0
#define HCI_CHANNEL_CONTROL 3
#define HCI_DEV_NONE 0xffff
#define HCIDEVUP _IOW('H', 201, int)

struct sockaddr_hci {
    sa_family_t hci_family;
    unsigned short hci_dev;
    unsigned short hci_channel;
};

#define DEFAULT_PORT 19540
#define MAX_LINE 256

/* ---------- small output buffer ---------- */

struct sbuf {
    char b[98304];
    size_t len;
};

static void sb_reset(struct sbuf *s) { s->len = 0; s->b[0] = 0; }

static void sb_add(struct sbuf *s, const char *fmt, ...)
{
    if (s->len + 512 >= sizeof(s->b)) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(s->b + s->len, sizeof(s->b) - s->len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        size_t add = (size_t)n;
        if (s->len + add >= sizeof(s->b)) add = sizeof(s->b) - s->len - 1;
        s->len += add;
        s->b[s->len] = 0;
    }
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

/* Keeps the line protocol intact: no pipes/newlines/control bytes. */
static void clean_field(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    for (; src && src[i] && i + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x20 || c == 0x7f || c == '|') c = ' ';
        dst[i] = (char)c;
    }
    dst[i] = 0;
}

/* ================= interfaces ================= */

static int iface_up(const char *name)
{
    char path[128];
    snprintf(path, sizeof(path), "/sys/class/net/%s/flags", name);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    unsigned v = 0;
    if (fscanf(f, "%x", &v) != 1) v = 0;
    fclose(f);
    return (v & 1u) ? 1 : 0;
}

static void cmd_ifaces(struct sbuf *out)
{
    DIR *d = opendir("/sys/class/net");
    if (!d) { sb_add(out, "ERR noif cannot list interfaces\n"); return; }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        if (strcmp(e->d_name, "bonding_masters") == 0) continue;
        char path[160], mac[32] = "-";
        unsigned long long rx = 0, tx = 0;
        snprintf(path, sizeof(path), "/sys/class/net/%s/address", e->d_name);
        FILE *f = fopen(path, "r");
        if (f) {
            if (fgets(mac, sizeof(mac), f)) {
                char *nl = strchr(mac, '\n');
                if (nl) *nl = 0;
            }
            fclose(f);
        }
        snprintf(path, sizeof(path), "/sys/class/net/%s/statistics/rx_bytes",
                 e->d_name);
        f = fopen(path, "r");
        if (f) { unsigned long long v = 0; if (fscanf(f, "%llu", &v) == 1) rx = v; fclose(f); }
        snprintf(path, sizeof(path), "/sys/class/net/%s/statistics/tx_bytes",
                 e->d_name);
        f = fopen(path, "r");
        if (f) { unsigned long long v = 0; if (fscanf(f, "%llu", &v) == 1) tx = v; fclose(f); }
        sb_add(out, "IF %s up=%d rx=%llu tx=%llu mac=%s\n", e->d_name,
               iface_up(e->d_name), rx, tx, mac);
    }
    closedir(d);
}

/* ================= packet capture ================= */

#define CAP_HOSTS 24
#define CAP_SAMPLES 12

enum { P_OTHER = 0, P_TCP, P_UDP, P_ICMP, P_ARP, P_IP6 };

struct cap_host {
    uint32_t ip;
    uint32_t pad;
    uint64_t pkts, bytes;
};

struct cap_sample {
    uint64_t t;
    uint8_t proto;
    uint8_t pad[3];
    uint32_t sip, dip;
    uint16_t sp, dp, len;
    uint16_t pad2;
};

static struct {
    pthread_mutex_t mu;
    int running;
    int fd;
    char ifname[IFNAMSIZ];
    uint64_t t0;
    uint64_t pkts, bytes;
    uint64_t proto[6];
    uint64_t bcast, mcast;
    struct cap_host hosts[CAP_HOSTS];
    struct cap_sample ring[CAP_SAMPLES];
    int ring_pos;
} cap;

static void cap_host_hit(uint32_t ip, uint64_t bytes)
{
    int slot = -1, free_slot = -1;
    for (int i = 0; i < CAP_HOSTS; i++) {
        if (cap.hosts[i].pkts == 0) {
            if (free_slot < 0) free_slot = i;
            continue;
        }
        if (cap.hosts[i].ip == ip) { slot = i; break; }
    }
    if (slot < 0) slot = free_slot >= 0 ? free_slot : 0;
    if (cap.hosts[slot].pkts != 0 && cap.hosts[slot].ip != ip) {
        /* replace the lightest talker */
        int worst = slot;
        for (int i = 0; i < CAP_HOSTS; i++)
            if (cap.hosts[i].pkts < cap.hosts[worst].pkts) worst = i;
        slot = worst;
    }
    if (cap.hosts[slot].ip != ip) {
        cap.hosts[slot].ip = ip;
        cap.hosts[slot].pkts = 0;
        cap.hosts[slot].bytes = 0;
    }
    cap.hosts[slot].pkts++;
    cap.hosts[slot].bytes += bytes;
}

static void cap_sample_add(uint64_t t, uint8_t proto, uint32_t sip,
                           uint32_t dip, uint16_t sp, uint16_t dp,
                           uint16_t len)
{
    struct cap_sample *s = &cap.ring[cap.ring_pos];
    s->t = t;
    s->proto = proto;
    s->sip = sip;
    s->dip = dip;
    s->sp = sp;
    s->dp = dp;
    s->len = len;
    cap.ring_pos = (cap.ring_pos + 1) % CAP_SAMPLES;
}

static void cap_frame(const uint8_t *p, int n, uint64_t t)
{
    if (n < 14) return;
    uint16_t ether = (uint16_t)((p[12] << 8) | p[13]);
    int off = 14;
    if (ether == 0x8100 && n >= 18) {
        ether = (uint16_t)((p[16] << 8) | p[17]);
        off = 18;
    }
    int mcast = (p[0] & 1) != 0;
    int bcast = (p[0] == 0xff && p[1] == 0xff && p[2] == 0xff &&
                 p[3] == 0xff && p[4] == 0xff && p[5] == 0xff);
    if (bcast) cap.bcast++;
    else if (mcast) cap.mcast++;

    uint32_t sip = 0, dip = 0;
    uint16_t sp = 0, dp = 0;
    uint8_t proto = P_OTHER;
    if (ether == 0x0800 && n >= off + 20) {
        const uint8_t *ip = p + off;
        int ihl = (ip[0] & 0x0f) * 4;
        if (ihl < 20) return;
        memcpy(&sip, ip + 12, 4);
        memcpy(&dip, ip + 16, 4);
        uint8_t ipp = ip[9];
        if (ipp == 6) {
            proto = P_TCP;
            if (n >= off + ihl + 4) {
                sp = (uint16_t)((ip[ihl] << 8) | ip[ihl + 1]);
                dp = (uint16_t)((ip[ihl + 2] << 8) | ip[ihl + 3]);
            }
        } else if (ipp == 17) {
            proto = P_UDP;
            if (n >= off + ihl + 4) {
                sp = (uint16_t)((ip[ihl] << 8) | ip[ihl + 1]);
                dp = (uint16_t)((ip[ihl + 2] << 8) | ip[ihl + 3]);
            }
        } else if (ipp == 1 || ipp == 58) {
            proto = P_ICMP;
        }
    } else if (ether == 0x0806) {
        proto = P_ARP;
    } else if (ether == 0x86dd) {
        proto = P_IP6;
        if (n >= off + 40) {
            memcpy(&sip, p + off + 8, 4);
            memcpy(&dip, p + off + 24, 4);
        }
    }
    cap.proto[proto]++;
    if (sip) cap_host_hit(sip, (uint64_t)n);
    cap_sample_add(t, proto, sip, dip, sp, dp, (uint16_t)n);
}

static void *cap_thread(void *arg)
{
    (void)arg;
    uint8_t buf[4096];
    for (;;) {
        pthread_mutex_lock(&cap.mu);
        int fd = cap.fd, running = cap.running;
        pthread_mutex_unlock(&cap.mu);
        if (!running || fd < 0) break;
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) continue;
        uint64_t t = now_ms();
        pthread_mutex_lock(&cap.mu);
        if (cap.running) {
            cap.pkts++;
            cap.bytes += (uint64_t)n;
            cap_frame(buf, (int)n, t);
        }
        pthread_mutex_unlock(&cap.mu);
    }
    return NULL;
}

static void cap_stop_locked(void)
{
    cap.running = 0;
    if (cap.fd >= 0) { close(cap.fd); cap.fd = -1; }
}

static void cmd_cap_start(struct sbuf *out, const char *ifname)
{
    if (!ifname || !*ifname) { sb_add(out, "ERR arg need an interface\n"); return; }
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
    int tmp = socket(AF_INET, SOCK_DGRAM, 0);
    if (tmp < 0) { sb_add(out, "ERR errno socket: %s\n", strerror(errno)); return; }
    if (ioctl(tmp, SIOCGIFINDEX, &ifr) < 0) {
        sb_add(out, "ERR noif unknown interface %s\n", ifname);
        close(tmp);
        return;
    }
    int idx = ifr.ifr_ifindex;
    close(tmp);

    int fd = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    if (fd < 0) {
        sb_add(out, "ERR noperm capture: %s\n", strerror(errno));
        return;
    }
    struct sockaddr_ll sll;
    memset(&sll, 0, sizeof(sll));
    sll.sll_family = AF_PACKET;
    sll.sll_protocol = htons(ETH_P_ALL);
    sll.sll_ifindex = idx;
    if (bind(fd, (struct sockaddr *)&sll, sizeof(sll)) < 0) {
        sb_add(out, "ERR nobind capture: %s\n", strerror(errno));
        close(fd);
        return;
    }
    struct timeval tv = { .tv_sec = 0, .tv_usec = 300000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    pthread_t th;
    int had_thread = 0;
    pthread_mutex_lock(&cap.mu);
    if (cap.running) {
        cap_stop_locked();
        had_thread = 1;
    }
    memset(cap.hosts, 0, sizeof(cap.hosts));
    memset(cap.ring, 0, sizeof(cap.ring));
    memset(cap.proto, 0, sizeof(cap.proto));
    cap.ring_pos = 0;
    cap.pkts = cap.bytes = cap.bcast = cap.mcast = 0;
    cap.t0 = now_ms();
    cap.fd = fd;
    cap.running = 1;
    snprintf(cap.ifname, sizeof(cap.ifname), "%s", ifname);
    pthread_mutex_unlock(&cap.mu);
    if (had_thread) usleep(400000);
    if (pthread_create(&th, NULL, cap_thread, NULL) != 0) {
        sb_add(out, "ERR thread cannot start capture thread\n");
        pthread_mutex_lock(&cap.mu);
        cap_stop_locked();
        pthread_mutex_unlock(&cap.mu);
        return;
    }
    pthread_detach(th);
    sb_add(out, "OK if=%s\n", ifname);
}

static void cmd_cap_stop(struct sbuf *out)
{
    pthread_mutex_lock(&cap.mu);
    cap_stop_locked();
    pthread_mutex_unlock(&cap.mu);
    sb_add(out, "OK\n");
}

static const char *proto_name(uint8_t p)
{
    switch (p) {
    case P_TCP: return "TCP";
    case P_UDP: return "UDP";
    case P_ICMP: return "ICMP";
    case P_ARP: return "ARP";
    case P_IP6: return "IP6";
    default: return "OTH";
    }
}

static void ip_str(uint32_t ip, char *dst, size_t cap)
{
    struct in_addr a;
    a.s_addr = ip;
    snprintf(dst, cap, "%s", inet_ntoa(a));
}

static void cmd_cap_stat(struct sbuf *out)
{
    pthread_mutex_lock(&cap.mu);
    if (cap.t0 == 0) {
        pthread_mutex_unlock(&cap.mu);
        sb_add(out, "CAP if=- running=0 secs=0 pkts=0 bytes=0 pps=0 Bps=0\n");
        sb_add(out, "PROTO tcp=0 udp=0 icmp=0 arp=0 other=0 ipv6=0 bcast=0 "
                    "mcast=0\n");
        return;
    }
    uint64_t secs = now_ms() - cap.t0;
    uint64_t pkts = cap.pkts, bytes = cap.bytes;
    int running = cap.running;
    char name[IFNAMSIZ];
    snprintf(name, sizeof(name), "%s", cap.ifname);
    unsigned long long pps = secs ? (pkts * 1000ull) / secs : 0;
    unsigned long long bps = secs ? (bytes * 1000ull) / secs : 0;
    sb_add(out, "CAP if=%s running=%d secs=%llu pkts=%llu bytes=%llu pps=%llu "
                "Bps=%llu\n", name, running,
           (unsigned long long)(secs / 1000), (unsigned long long)pkts,
           (unsigned long long)bytes, pps, bps);
    sb_add(out, "PROTO tcp=%llu udp=%llu icmp=%llu arp=%llu other=%llu "
                "ipv6=%llu bcast=%llu mcast=%llu\n",
           (unsigned long long)cap.proto[P_TCP],
           (unsigned long long)cap.proto[P_UDP],
           (unsigned long long)cap.proto[P_ICMP],
           (unsigned long long)cap.proto[P_ARP],
           (unsigned long long)cap.proto[P_OTHER],
           (unsigned long long)cap.proto[P_IP6],
           (unsigned long long)cap.bcast, (unsigned long long)cap.mcast);
    /* top talkers, by packets */
    struct cap_host tmp[CAP_HOSTS];
    memcpy(tmp, cap.hosts, sizeof(tmp));
    for (int i = 0; i < CAP_HOSTS; i++)
        for (int j = i + 1; j < CAP_HOSTS; j++)
            if (tmp[j].pkts > tmp[i].pkts) {
                struct cap_host t = tmp[i];
                tmp[i] = tmp[j];
                tmp[j] = t;
            }
    int shown = 0;
    for (int i = 0; i < CAP_HOSTS && shown < 6; i++) {
        if (tmp[i].pkts == 0) continue;
        char ip[32];
        ip_str(tmp[i].ip, ip, sizeof(ip));
        sb_add(out, "TOP %s pkts=%llu bytes=%llu\n", ip,
               (unsigned long long)tmp[i].pkts,
               (unsigned long long)tmp[i].bytes);
        shown++;
    }
    int pos = cap.ring_pos;
    for (int i = 0; i < CAP_SAMPLES; i++) {
        int k = (pos - 1 - i + CAP_SAMPLES * 2) % CAP_SAMPLES;
        struct cap_sample *s = &cap.ring[k];
        if (s->t == 0) continue;
        char a[32], b[32];
        ip_str(s->sip, a, sizeof(a));
        ip_str(s->dip, b, sizeof(b));
        if (s->proto == P_TCP || s->proto == P_UDP)
            sb_add(out, "PKT %llu %s %s:%u > %s:%u len=%u\n",
                   (unsigned long long)s->t, proto_name(s->proto), a, s->sp,
                   b, s->dp, s->len);
        else
            sb_add(out, "PKT %llu %s %s > %s len=%u\n",
                   (unsigned long long)s->t, proto_name(s->proto), a, b,
                   s->len);
    }
    pthread_mutex_unlock(&cap.mu);
}

/* ================= wireless (nl80211) ================= */

#define NL_BUF 16384

static int nl_open(void)
{
    int fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
    if (fd < 0) return -1;
    struct sockaddr_nl sa;
    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int nl_send(int fd, struct nlmsghdr *nlh)
{
    struct sockaddr_nl dst;
    memset(&dst, 0, sizeof(dst));
    dst.nl_family = AF_NETLINK;
    nlh->nlmsg_seq = 1;
    nlh->nlmsg_pid = 0;
    struct iovec iov = { .iov_base = nlh, .iov_len = nlh->nlmsg_len };
    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_name = &dst;
    msg.msg_namelen = sizeof(dst);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    return sendmsg(fd, &msg, 0);
}

static int genl_family(int fd, const char *name)
{
    char buf[512];
    memset(buf, 0, sizeof(buf));
    struct nlmsghdr *nlh = (struct nlmsghdr *)buf;
    nlh->nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN);
    nlh->nlmsg_type = GENL_ID_CTRL;
    nlh->nlmsg_flags = NLM_F_REQUEST;
    struct genlmsghdr *gh = (struct genlmsghdr *)NLMSG_DATA(nlh);
    gh->cmd = CTRL_CMD_GETFAMILY;
    gh->version = 1;
    size_t need = NLMSG_ALIGN(nlh->nlmsg_len) +
                  NLA_ALIGN(NLA_HDRLEN + (int)strlen(name) + 1);
    if (need > sizeof(buf)) return -1;
    struct nlattr *na = (struct nlattr *)(buf + NLMSG_ALIGN(nlh->nlmsg_len));
    na->nla_type = CTRL_ATTR_FAMILY_NAME;
    na->nla_len = (uint16_t)(NLA_HDRLEN + strlen(name) + 1);
    memcpy((char *)na + NLA_HDRLEN, name, strlen(name) + 1);
    nlh->nlmsg_len = (uint32_t)need;
    if (nl_send(fd, nlh) < 0) return -1;
    char rbuf[NL_BUF];
    ssize_t n = recv(fd, rbuf, sizeof(rbuf), 0);
    if (n < (ssize_t)sizeof(struct nlmsghdr)) return -1;
    struct nlmsghdr *rh = (struct nlmsghdr *)rbuf;
    if (rh->nlmsg_type == NLMSG_ERROR) return -1;
    struct genlmsghdr *rgh = (struct genlmsghdr *)NLMSG_DATA(rh);
    int len = (int)rh->nlmsg_len - (int)NLMSG_LENGTH(GENL_HDRLEN);
    struct nlattr *a = (struct nlattr *)((char *)rgh + GENL_HDRLEN);
    while (len >= (int)NLA_HDRLEN && a->nla_len >= NLA_HDRLEN &&
           (int)a->nla_len <= len) {
        if ((a->nla_type & NLA_TYPE_MASK) == CTRL_ATTR_FAMILY_ID) {
            uint16_t id = 0;
            memcpy(&id, (char *)a + NLA_HDRLEN, sizeof(id));
            return (int)id;
        }
        int step = NLA_ALIGN((int)a->nla_len);
        len -= step;
        a = (struct nlattr *)((char *)a + step);
    }
    return -1;
}

static int wifi_iface(char *name, size_t cap)
{
    DIR *d = opendir("/sys/class/net");
    if (!d) return -1;
    char best[IFNAMSIZ] = "";
    int best_score = -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char path[300];
        snprintf(path, sizeof(path), "/sys/class/net/%s/phy80211", e->d_name);
        struct stat st;
        if (lstat(path, &st) != 0) continue;
        int score = 0;
        if (strncmp(e->d_name, "wlan", 4) == 0) score += 4;
        if (iface_up(e->d_name)) score += 2;
        if (score > best_score) {
            best_score = score;
            snprintf(best, sizeof(best), "%s", e->d_name);
        }
    }
    closedir(d);
    if (best_score < 0) return -1;
    snprintf(name, cap, "%s", best);
    return 0;
}

static void attr_add(struct nlmsghdr *nlh, int maxlen, int type,
                     const void *data, int len)
{
    int total = NLA_HDRLEN + len;
    int aligned = NLA_ALIGN(total);
    if ((int)nlh->nlmsg_len + aligned > maxlen) return;
    struct nlattr *na = (struct nlattr *)((char *)nlh + NLMSG_ALIGN(nlh->nlmsg_len));
    na->nla_type = (uint16_t)type;
    na->nla_len = (uint16_t)total;
    if (len) memcpy((char *)na + NLA_HDRLEN, data, (size_t)len);
    memset((char *)na + total, 0, (size_t)(aligned - total));
    nlh->nlmsg_len += (uint32_t)aligned;
}

static int nl80211_trigger_scan(int fd, int family, int ifindex)
{
    char buf[256];
    memset(buf, 0, sizeof(buf));
    struct nlmsghdr *nlh = (struct nlmsghdr *)buf;
    nlh->nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN);
    nlh->nlmsg_type = (uint16_t)family;
    nlh->nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
    struct genlmsghdr *gh = (struct genlmsghdr *)NLMSG_DATA(nlh);
    gh->cmd = NL80211_CMD_TRIGGER_SCAN;
    gh->version = 0;
    attr_add(nlh, sizeof(buf), NL80211_ATTR_IFINDEX, &ifindex, 4);
    /* Wildcard SSID: one nested attribute of zero payload. */
    {
        char inner[8];
        memset(inner, 0, sizeof(inner));
        struct nlattr *in = (struct nlattr *)inner;
        in->nla_type = 1;
        in->nla_len = (uint16_t)NLA_HDRLEN;
        attr_add(nlh, sizeof(buf),
                 NL80211_ATTR_SCAN_SSIDS | NLA_F_NESTED, inner,
                 NLA_HDRLEN);
    }
    if (nl_send(fd, nlh) < 0) return -errno;
    char rbuf[NL_BUF];
    ssize_t n = recv(fd, rbuf, sizeof(rbuf), 0);
    if (n < (ssize_t)sizeof(struct nlmsghdr)) return -errno;
    struct nlmsghdr *rh = (struct nlmsghdr *)rbuf;
    if (rh->nlmsg_type == NLMSG_ERROR) {
        struct nlmsgerr *err = (struct nlmsgerr *)NLMSG_DATA(rh);
        return err->error;
    }
    return 0;
}

struct bss_rec {
    char ssid[64];
    char bssid[20];
    int freq;
    int rssi;
    int sec;        /* 0 open, 1 wep, 2 wpa, 3 wpa2, 4 wpa3 */
    int wps;
    int hidden;
};

static void parse_ie(const uint8_t *ie, int ie_len, struct bss_rec *b, int cap_priv)
{
    int i = 0;
    int has_rsn = 0, has_wpa = 0, has_sae = 0;
    while (i + 2 <= ie_len) {
        int id = ie[i], len = ie[i + 1];
        if (i + 2 + len > ie_len) break;
        const uint8_t *d = ie + i + 2;
        if (id == 0 && len > 0 && len < (int)sizeof(b->ssid)) {
            memcpy(b->ssid, d, (size_t)len);
            b->ssid[len] = 0;
        } else if (id == 48 && len >= 2) {
            has_rsn = 1;
            /* walk RSN: version(2), group cipher(4), pairwise list, akm list */
            int p = 2;
            if (p + 4 <= len) {
                int pc = d[p + 2] | (d[p + 3] << 8);
                p += 4 + 4 * pc;
                if (p + 2 <= len) {
                    int ac = d[p] | (d[p + 1] << 8);
                    p += 2;
                    for (int k = 0; k < ac && p + 4 <= len; k++, p += 4) {
                        /* 00:0f:ac:<type>; type 8 = SAE, 9 = FT-SAE */
                        if (d[p] == 0x00 && d[p + 1] == 0x0f && d[p + 2] == 0xac &&
                            (d[p + 3] == 8 || d[p + 3] == 9))
                            has_sae = 1;
                    }
                }
            }
        } else if (id == 221 && len >= 4 && d[0] == 0x00 && d[1] == 0x50 &&
                   d[2] == 0xf2) {
            if (d[3] == 0x01) has_wpa = 1;
            else if (d[3] == 0x04) b->wps = 1;
        }
        i += 2 + len;
    }
    if (has_rsn) b->sec = has_sae ? 4 : 3;
    else if (has_wpa) b->sec = 2;
    else if (cap_priv) b->sec = 1;
    else b->sec = 0;
}

static int wifi_dump(int fd, int family, int ifindex, struct bss_rec *out,
                     int max)
{
    char buf[256];
    memset(buf, 0, sizeof(buf));
    struct nlmsghdr *nlh = (struct nlmsghdr *)buf;
    nlh->nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN);
    nlh->nlmsg_type = (uint16_t)family;
    nlh->nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    struct genlmsghdr *gh = (struct genlmsghdr *)NLMSG_DATA(nlh);
    gh->cmd = NL80211_CMD_GET_SCAN;
    gh->version = 0;
    attr_add(nlh, sizeof(buf), NL80211_ATTR_IFINDEX, &ifindex, 4);
    if (nl_send(fd, nlh) < 0) return -1;
    int count = 0;
    for (;;) {
        char rbuf[NL_BUF];
        ssize_t n = recv(fd, rbuf, sizeof(rbuf), 0);
        if (n <= 0) break;
        int done = 0;
        for (struct nlmsghdr *h = (struct nlmsghdr *)rbuf; NLMSG_OK(h, (unsigned)n);
             h = NLMSG_NEXT(h, n)) {
            if (h->nlmsg_type == NLMSG_DONE) { done = 1; break; }
            if (h->nlmsg_type == NLMSG_ERROR) { done = 1; break; }
            if (h->nlmsg_type != (uint16_t)family) continue;
            struct genlmsghdr *g = (struct genlmsghdr *)NLMSG_DATA(h);
            int alen = (int)h->nlmsg_len - (int)NLMSG_LENGTH(GENL_HDRLEN);
            struct nlattr *a = (struct nlattr *)((char *)g + GENL_HDRLEN);
            struct nlattr *bss = NULL;
            while (alen >= (int)NLA_HDRLEN && a->nla_len >= NLA_HDRLEN &&
                   (int)a->nla_len <= alen) {
                if ((a->nla_type & NLA_TYPE_MASK) == NL80211_ATTR_BSS)
                    bss = a;
                int step = NLA_ALIGN((int)a->nla_len);
                alen -= step;
                a = (struct nlattr *)((char *)a + step);
            }
            if (!bss || count >= max) continue;
            struct bss_rec b;
            memset(&b, 0, sizeof(b));
            int blen = (int)bss->nla_len - NLA_HDRLEN;
            struct nlattr *s = (struct nlattr *)((char *)bss + NLA_HDRLEN);
            int cap_priv = 0;
            while (blen >= (int)NLA_HDRLEN && s->nla_len >= NLA_HDRLEN &&
                   (int)s->nla_len <= blen) {
                int type = s->nla_type & NLA_TYPE_MASK;
                const void *d = (const char *)s + NLA_HDRLEN;
                int dlen = (int)s->nla_len - NLA_HDRLEN;
                if (type == NL80211_BSS_BSSID && dlen >= 6) {
                    const uint8_t *m = (const uint8_t *)d;
                    snprintf(b.bssid, sizeof(b.bssid),
                             "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1],
                             m[2], m[3], m[4], m[5]);
                } else if (type == NL80211_BSS_FREQUENCY && dlen >= 4) {
                    memcpy(&b.freq, d, 4);
                } else if (type == NL80211_BSS_SIGNAL_MBM && dlen >= 4) {
                    int32_t mbm;
                    memcpy(&mbm, d, 4);
                    b.rssi = mbm / 100;
                } else if (type == NL80211_BSS_CAPABILITY && dlen >= 2) {
                    uint16_t cap;
                    memcpy(&cap, d, 2);
                    cap_priv = (cap & 0x0010) != 0;
                } else if (type == NL80211_BSS_INFORMATION_ELEMENTS) {
                    parse_ie((const uint8_t *)d, dlen, &b, cap_priv);
                }
                int step = NLA_ALIGN((int)s->nla_len);
                blen -= step;
                s = (struct nlattr *)((char *)s + step);
            }
            if (b.sec == 0 && cap_priv) b.sec = 1;
            if (b.ssid[0] == 0) b.hidden = 1;
            out[count++] = b;
        }
        if (done) break;
    }
    return count;
}

static const char *sec_name(int sec)
{
    switch (sec) {
    case 0: return "OPEN";
    case 1: return "WEP";
    case 2: return "WPA";
    case 3: return "WPA2";
    default: return "WPA3";
    }
}

static void cmd_wifi_info(struct sbuf *out)
{
    char name[IFNAMSIZ];
    if (wifi_iface(name, sizeof(name)) != 0) {
        sb_add(out, "WIFI iface=- wiphy=- state=none\n");
        return;
    }
    sb_add(out, "WIFI iface=%s wiphy=1 state=%s\n", name,
           iface_up(name) ? "up" : "down");
}

static void cmd_wifi_scan(struct sbuf *out)
{
    char name[IFNAMSIZ];
    if (wifi_iface(name, sizeof(name)) != 0) {
        sb_add(out, "ERR nowifi no wireless interface\n");
        return;
    }
    int ifindex = (int)if_nametoindex(name);
    int fd = nl_open();
    if (fd < 0) { sb_add(out, "ERR nlopen netlink socket: %s\n", strerror(errno)); return; }
    int family = genl_family(fd, "nl80211");
    if (family < 0) {
        sb_add(out, "ERR nlnl80211 nl80211 not available\n");
        close(fd);
        return;
    }
    int rc = nl80211_trigger_scan(fd, family, ifindex);
    if (rc < 0 && rc != -EALREADY && rc != -EBUSY) {
        sb_add(out, "ERR nlsync scan trigger failed: %s\n", strerror(-rc));
        close(fd);
        return;
    }
    struct bss_rec bss[48];
    int n = 0;
    for (int i = 0; i < 40; i++) {
        n = wifi_dump(fd, family, ifindex, bss, 48);
        if (n > 0) break;
        usleep(150000);
    }
    close(fd);
    if (n < 0) { sb_add(out, "ERR nldump scan dump failed\n"); return; }
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (bss[j].rssi > bss[i].rssi) {
                struct bss_rec t = bss[i];
                bss[i] = bss[j];
                bss[j] = t;
            }
    sb_add(out, "WIFI iface=%s count=%d\n", name, n);
    for (int i = 0; i < n; i++) {
        char ssid[96];
        clean_field(ssid, sizeof(ssid), bss[i].hidden ? "(hidden)" : bss[i].ssid);
        int ch = 0;
        if (bss[i].freq == 2484) ch = 14;
        else if (bss[i].freq >= 2412 && bss[i].freq <= 2472)
            ch = (bss[i].freq - 2407) / 5;
        else if (bss[i].freq >= 5000) ch = (bss[i].freq - 5000) / 5;
        sb_add(out, "BSS ssid=%s|bssid=%s|ch=%d|freq=%d|rssi=%d|sec=%s|wps=%d\n",
               ssid, bss[i].bssid, ch, bss[i].freq, bss[i].rssi,
               sec_name(bss[i].sec), bss[i].wps);
    }
}

/* ================= BLE (raw HCI, LE scanning) ================= */

#define HCI_OP_LE_SET_SCAN_PARAMS 0x200b
#define HCI_OP_LE_SET_SCAN_ENABLE 0x200c
#define BLE_MAX 32

struct ble_dev {
    uint8_t addr[6];
    uint8_t atype;
    int rssi;
    char name[32];
    int has_name;
    int flags;
    int txp;
    int has_txp;
};

static int bt_present(void) { return access("/sys/class/bluetooth/hci0", F_OK) == 0; }

static int hci_devup(int dev)
{
    int ctl = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, BTPROTO_HCI);
    if (ctl < 0) return -1;
    int rc = ioctl(ctl, HCIDEVUP, dev);
    int e = errno;
    close(ctl);
    if (rc < 0 && e != EALREADY) { errno = e; return -1; }
    return 0;
}

static int hci_raw_open(int dev)
{
    int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC,
                     BTPROTO_HCI);
    if (fd < 0) return -1;
    struct sockaddr_hci a;
    memset(&a, 0, sizeof(a));
    a.hci_family = AF_BLUETOOTH;
    a.hci_dev = (unsigned short)dev;
    a.hci_channel = HCI_CHANNEL_RAW;
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int hci_cmd(int fd, uint16_t op, const uint8_t *param, int plen)
{
    uint8_t buf[64];
    if (plen < 0 || plen > (int)sizeof(buf) - 4) return -1;
    buf[0] = 0x01; /* H4 command */
    buf[1] = (uint8_t)(op & 0xff);
    buf[2] = (uint8_t)(op >> 8);
    buf[3] = (uint8_t)plen;
    if (plen) memcpy(buf + 4, param, (size_t)plen);
    ssize_t n = write(fd, buf, (size_t)(4 + plen));
    return n == 4 + plen ? 0 : -1;
}

static void ble_adv_name(const uint8_t *data, int len, struct ble_dev *d)
{
    int i = 0;
    unsigned flags = 0;
    while (i + 2 <= len) {
        int l = data[i];
        if (l == 0) break;
        if (i + 1 + l > len) break;
        int type = data[i + 1];
        const uint8_t *v = data + i + 2;
        int vlen = l - 1;
        if ((type == 0x08 || type == 0x09) && vlen > 0) {
            int k = 0;
            for (; k < vlen && k < (int)sizeof(d->name) - 1; k++)
                d->name[k] = (char)(v[k] >= 0x20 && v[k] < 0x7f ? v[k] : '.');
            d->name[k] = 0;
            d->has_name = 1;
        } else if (type == 0x01 && vlen > 0) {
            flags = v[0];
        } else if (type == 0x0a && vlen > 0) {
            d->txp = (int8_t)v[0];
            d->has_txp = 1;
        }
        i += 1 + l;
    }
    d->flags = (int)flags;
}

static struct ble_dev *ble_lookup(struct ble_dev *t, int *n, const uint8_t *addr)
{
    for (int i = 0; i < *n; i++)
        if (memcmp(t[i].addr, addr, 6) == 0) return &t[i];
    if (*n >= BLE_MAX) return NULL;
    struct ble_dev *d = &t[(*n)++];
    memset(d, 0, sizeof(*d));
    memcpy(d->addr, addr, 6);
    return d;
}

static void cmd_ble_info(struct sbuf *out)
{
    if (!bt_present()) {
        sb_add(out, "ERR nobt no Bluetooth controller (hci0)\n");
        return;
    }
    sb_add(out, "BLE index=0 present=1 path=/sys/class/bluetooth/hci0\n");
}

static void cmd_ble_scan(struct sbuf *out, int secs)
{
    if (secs < 1) secs = 1;
    if (secs > 20) secs = 20;
    if (!bt_present()) {
        sb_add(out, "ERR nobt no Bluetooth controller (hci0)\n");
        return;
    }
    if (hci_devup(0) != 0) {
        sb_add(out, "ERR btup cannot bring hci0 up: %s\n", strerror(errno));
        return;
    }
    int fd = hci_raw_open(0);
    if (fd < 0) {
        sb_add(out, "ERR btsock HCI raw socket: %s\n", strerror(errno));
        return;
    }
    /* active scan, 30 ms interval / 30 ms window, public address, accept all */
    uint8_t sp[7] = { 0x01, 0x30, 0x00, 0x30, 0x00, 0x00, 0x00 };
    uint8_t en[2] = { 0x01, 0x00 };
    if (hci_cmd(fd, HCI_OP_LE_SET_SCAN_PARAMS, sp, sizeof(sp)) != 0 ||
        hci_cmd(fd, HCI_OP_LE_SET_SCAN_ENABLE, en, sizeof(en)) != 0) {
        sb_add(out, "ERR btcmd LE scan command failed: %s\n", strerror(errno));
        close(fd);
        return;
    }
    struct ble_dev devs[BLE_MAX];
    int ndev = 0;
    uint64_t end = now_ms() + (uint64_t)secs * 1000u;
    while (now_ms() < end) {
        uint8_t buf[512];
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                usleep(20000);
                continue;
            }
            break;
        }
        if (n < 4) continue;
        const uint8_t *ev = buf;
        int n2 = (int)n;
        if (ev[0] == 0x04) { ev++; n2--; }
        if (n2 < 3) continue;
        int code = ev[0];
        int plen = ev[1];
        if (code != 0x3e || plen < 1 || ev[2] != 0x02) continue;
        if (n2 < 4) continue;
        int num = ev[3];
        int off = 4;
        for (int i = 0; i < num; i++) {
            if (off + 10 > n2) break;
            int atype = ev[off + 1];
            const uint8_t *addr = ev + off + 2;
            int dlen = ev[off + 8];
            if (off + 9 + dlen + 1 > n2) break;
            const uint8_t *data = ev + off + 9;
            int rssi = (int8_t)ev[off + 9 + dlen];
            struct ble_dev *d = ble_lookup(devs, &ndev, addr);
            if (d) {
                d->atype = (uint8_t)atype;
                d->rssi = rssi;
                ble_adv_name(data, dlen, d);
            }
            off += 10 + dlen;
        }
    }
    uint8_t offcmd[2] = { 0x00, 0x00 };
    (void)hci_cmd(fd, HCI_OP_LE_SET_SCAN_ENABLE, offcmd, sizeof(offcmd));
    close(fd);
    for (int i = 0; i < ndev; i++)
        for (int j = i + 1; j < ndev; j++)
            if (devs[j].rssi > devs[i].rssi) {
                struct ble_dev t = devs[i];
                devs[i] = devs[j];
                devs[j] = t;
            }
    sb_add(out, "BLE scanned=%d count=%d\n", secs, ndev);
    for (int i = 0; i < ndev; i++) {
        char addr[20], nm[40];
        snprintf(addr, sizeof(addr), "%02x:%02x:%02x:%02x:%02x:%02x",
                 devs[i].addr[5], devs[i].addr[4], devs[i].addr[3],
                 devs[i].addr[2], devs[i].addr[1], devs[i].addr[0]);
        clean_field(nm, sizeof(nm), devs[i].has_name ? devs[i].name : "-");
        sb_add(out, "DEV addr=%s|type=%d|rssi=%d|name=%s|flags=0x%x|txp=%d\n",
               addr, devs[i].atype, devs[i].rssi, nm, devs[i].flags,
               devs[i].has_txp ? devs[i].txp : -127);
    }
}

/* ================= dispatch ================= */

/* Appends one line to /opt/state/debug/np.log so the service can be audited
 * from the shell without attaching a debugger. */
static void np_log(const char *fmt, ...)
{
    FILE *f = fopen("/opt/state/debug/np.log", "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static void handle_line(const char *line, struct sbuf *out)
{
    np_log("cmd %s", line);
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "%s", line);
    char *save = NULL;
    char *op = strtok_r(cmd, " \t\r\n", &save);
    if (!op) { sb_add(out, "ERR badcmd empty\n"); return; }
    if (strcmp(op, "PING") == 0) {
        sb_add(out, "NOVANETPROBE 1 caps=capture,wifi,ble\n");
    } else if (strcmp(op, "IFACES") == 0) {
        cmd_ifaces(out);
    } else if (strcmp(op, "CAP") == 0) {
        char *sub = strtok_r(NULL, " \t\r\n", &save);
        if (!sub) { sb_add(out, "ERR badcmd CAP needs a subcommand\n"); return; }
        if (strcmp(sub, "START") == 0) {
            char *ifn = strtok_r(NULL, " \t\r\n", &save);
            cmd_cap_start(out, ifn);
        } else if (strcmp(sub, "STOP") == 0) {
            cmd_cap_stop(out);
        } else if (strcmp(sub, "STAT") == 0) {
            cmd_cap_stat(out);
        } else {
            sb_add(out, "ERR badcmd unknown CAP subcommand\n");
        }
    } else if (strcmp(op, "WIFI") == 0) {
        char *sub = strtok_r(NULL, " \t\r\n", &save);
        if (sub && strcmp(sub, "SCAN") == 0) cmd_wifi_scan(out);
        else cmd_wifi_info(out);
    } else if (strcmp(op, "SLEEP") == 0) {
        char *s = strtok_r(NULL, " \t\r\n", &save);
        int ms = s ? atoi(s) : 0;
        if (ms > 0) usleep((useconds_t)ms * 1000u);
        sb_add(out, "OK\n");
    } else if (strcmp(op, "BLE") == 0) {
        char *sub = strtok_r(NULL, " \t\r\n", &save);
        if (sub && strcmp(sub, "SCAN") == 0) {
            char *s = strtok_r(NULL, " \t\r\n", &save);
            cmd_ble_scan(out, s ? atoi(s) : 6);
        } else {
            cmd_ble_info(out);
        }
    } else {
        sb_add(out, "ERR badcmd unknown command\n");
    }
}

/* ================= server ================= */

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void serve(int port)
{
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) { fprintf(stderr, "socket: %s\n", strerror(errno)); return; }
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((uint16_t)port);
    if (bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        fprintf(stderr, "bind: %s\n", strerror(errno));
        close(lfd);
        return;
    }
    if (listen(lfd, 4) < 0) { close(lfd); return; }
    printf("nova-netprobe listening on 127.0.0.1:%d\n", port);
    fflush(stdout);
    while (!g_stop) {
        int fd = accept(lfd, NULL, NULL);
        if (fd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        char line[512];
        size_t have = 0;
        for (;;) {
            char c;
            ssize_t n = recv(fd, &c, 1, 0);
            if (n <= 0) {
                if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
                break;
            }
            if (c == '\n') {
                line[have] = 0;
                have = 0;
                struct sbuf out;
                sb_reset(&out);
                handle_line(line, &out);
                sb_add(&out, "--END\n");
                size_t sent = 0;
                while (sent < out.len) {
                    ssize_t w = send(fd, out.b + sent, out.len - sent, 0);
                    if (w <= 0) break;
                    sent += (size_t)w;
                }
            } else if (have + 1 < sizeof(line)) {
                line[have++] = c;
            }
        }
        close(fd);
    }
    close(lfd);
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    pthread_mutex_init(&cap.mu, NULL);
    cap.fd = -1;

    int port = DEFAULT_PORT;
    int i = 1;
    int ran_script = 0;
    while (i < argc) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = atoi(argv[i + 1]);
            i += 2;
        } else if (strcmp(argv[i], "-x") == 0) {
            struct sbuf out;
            sb_reset(&out);
            handle_line(argv[i + 1] ? argv[i + 1] : "", &out);
            fputs(out.b, stdout);
            fputs("--END\n", stdout);
            ran_script = 1;
            i += 2;
        } else if (strcmp(argv[i], "-h") == 0) {
            printf("nova-netprobe [-x \"CMD\"]... [--port N]\n");
            return 0;
        } else {
            i++;
        }
    }
    if (ran_script) return 0;
    np_log("listen port=%d", port);
    serve(port);
    return 0;
}
