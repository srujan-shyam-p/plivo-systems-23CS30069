/* RELIABLE SENDER (C)
 *
 * This sender implements a simple selective ARQ protocol. It forwards incoming
 * frames from the harness source to the relay, tracks feedback from the
 * receiver, and retransmits unacknowledged frames before their deadlines.
 *
 * Ports (all 127.0.0.1):
 *   bind 47010  <- harness source delivers frame i here at t0 + i*20ms
 *   send 47001  -> relay uplink toward the receiver
 *   bind 47004  <- feedback from your receiver, via the relay
 *
 * Env vars: T0, DURATION_S, DELAY_MS.
 */

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define MAX_FRAMES 8192
#define PAYLOAD_BYTES 160
#define HEADER_BYTES 5
#define DATA_PKT_BYTES (HEADER_BYTES + PAYLOAD_BYTES)
#define MAX_SENDS 3
#define RESEND_MS 50.0
#define FRAME_MS 20.0

static double now_seconds(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec + tv.tv_usec / 1e6;
}

static uint32_t read_u32(const unsigned char *p) {
    uint32_t x;
    memcpy(&x, p, sizeof x);
    return ntohl(x);
}

static void write_u32(unsigned char *p, uint32_t x) {
    x = htonl(x);
    memcpy(p, &x, sizeof x);
}

struct frame_entry {
    int present;
    int acked;
    int sends;
    uint32_t seq;
    double last_send;
    unsigned char payload[PAYLOAD_BYTES];
};

int main(void) {
    int source_fd, feedback_fd;
    struct sockaddr_in source_addr = {0};
    struct sockaddr_in relay_addr = {0};
    struct sockaddr_in from_addr = {0};
    socklen_t from_len = sizeof from_addr;
    struct frame_entry frames[MAX_FRAMES] = {0};
    uint32_t min_seq = 0;
    uint32_t max_seq = 0;
    int have_any = 0;
    double t0 = 0.0;
    double delay_ms = 0.0;

    const char *t0_env = getenv("T0");
    const char *delay_env = getenv("DELAY_MS");
    if (!t0_env || !delay_env) {
        fprintf(stderr, "T0 and DELAY_MS must be set\n");
        return 1;
    }
    t0 = strtod(t0_env, NULL);
    delay_ms = strtod(delay_env, NULL);
    printf("SENDER: Started, T0=%f, DELAY_MS=%f\n", t0, delay_ms);
    fflush(stdout);

    source_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (source_fd < 0) {
        perror("socket");
        return 1;
    }
    source_addr.sin_family = AF_INET;
    source_addr.sin_port = htons(47010);
    source_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (bind(source_fd, (struct sockaddr *)&source_addr,
             sizeof source_addr) < 0) {
        perror("bind 47010");
        return 1;
    }

    feedback_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (feedback_fd < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_in feedback_bind = {0};
    feedback_bind.sin_family = AF_INET;
    feedback_bind.sin_port = htons(47004);
    feedback_bind.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (bind(feedback_fd, (struct sockaddr *)&feedback_bind,
             sizeof feedback_bind) < 0) {
        perror("bind 47004");
        return 1;
    }

    relay_addr.sin_family = AF_INET;
    relay_addr.sin_port = htons(47001);
    relay_addr.sin_addr.s_addr = inet_addr("127.0.0.1");

    unsigned char recv_buf[2048];

    while (1) {
        double current = now_seconds();
        double next_timeout = RESEND_MS / 1000.0;
        int have_timer = 0;

        for (uint32_t seq = min_seq; seq < max_seq; seq++) {
            struct frame_entry *entry = &frames[seq % MAX_FRAMES];
            if (!entry->present || entry->acked || entry->sends == 0 || entry->sends >= MAX_SENDS) {
                continue;
            }
            double deadline = t0 + delay_ms / 1000.0 + seq * FRAME_MS / 1000.0;
            if (current >= deadline) {
                continue;
            }
            double next_send = entry->last_send + RESEND_MS / 1000.0;
            if (next_send <= current && entry->sends < MAX_SENDS) {
                entry->sends++;
                entry->last_send = current;
                unsigned char pkt[DATA_PKT_BYTES];
                write_u32(pkt, seq);
                pkt[4] = 0;
                memcpy(pkt + HEADER_BYTES, entry->payload, PAYLOAD_BYTES);
                ssize_t sent = sendto(source_fd, pkt, DATA_PKT_BYTES, 0,
                                      (struct sockaddr *)&relay_addr,
                                      sizeof relay_addr);
                (void)sent;
            }
            double wait = next_send - current;
            if (!have_timer || wait < next_timeout) {
                next_timeout = wait;
                have_timer = 1;
            }
        }

        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(source_fd, &readfds);
        FD_SET(feedback_fd, &readfds);
        int maxfd = source_fd > feedback_fd ? source_fd : feedback_fd;

        struct timeval tv;
        if (have_timer) {
            if (next_timeout < 0) next_timeout = 0;
            tv.tv_sec = (int)next_timeout;
            tv.tv_usec = (int)((next_timeout - tv.tv_sec) * 1e6);
        } else {
            tv.tv_sec = 0;
            tv.tv_usec = 100000;
        }

        int ready = select(maxfd + 1, &readfds, NULL, NULL, &tv);
        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("select");
            break;
        }

        from_len = sizeof from_addr;
        if (FD_ISSET(source_fd, &readfds)) {
            ssize_t n = recvfrom(source_fd, recv_buf, sizeof recv_buf, 0,
                                 (struct sockaddr *)&from_addr, &from_len);
            if (n >= 4 + PAYLOAD_BYTES) {
                uint32_t seq = read_u32(recv_buf);
                printf("SENDER: Received seq %u (len=%zd) from source\n", seq, n);
                fflush(stdout);
                if (seq < MAX_FRAMES * 4u) {
                    struct frame_entry *entry = &frames[seq % MAX_FRAMES];
                    if (!entry->present || entry->seq != seq) {
                        entry->present = 1;
                        entry->seq = seq;
                        entry->acked = 0;
                        entry->sends = 1;
                        entry->last_send = now_seconds();
                        memcpy(entry->payload, recv_buf + 4, PAYLOAD_BYTES);
                        if (!have_any || seq >= max_seq) {
                            if (!have_any) {
                                min_seq = seq;
                                max_seq = seq + 1;
                            } else if (seq >= max_seq) {
                                max_seq = seq + 1;
                            }
                            have_any = 1;
                        }
                        if (seq < min_seq) {
                            min_seq = seq;
                        }

                        unsigned char pkt[DATA_PKT_BYTES];
                        write_u32(pkt, seq);
                        pkt[4] = 0;
                        memcpy(pkt + HEADER_BYTES, entry->payload, PAYLOAD_BYTES);
                        ssize_t sent = sendto(source_fd, pkt, DATA_PKT_BYTES, 0,
                                              (struct sockaddr *)&relay_addr,
                                              sizeof relay_addr);
                        printf("SENDER: Forwarded seq %u to relay (sent=%zd)\n", seq, sent);
                        fflush(stdout);
                    }
                }
            } else {
                printf("SENDER: Received short packet len=%zd from source\n", n);
                fflush(stdout);
            }
        }

        from_len = sizeof from_addr;
        if (FD_ISSET(feedback_fd, &readfds)) {
            ssize_t n = recvfrom(feedback_fd, recv_buf, sizeof recv_buf, 0,
                                 (struct sockaddr *)&from_addr, &from_len);
            if (n >= 13 && recv_buf[0] == 1) {
                int32_t base;
                memcpy(&base, recv_buf + 1, sizeof base);
                base = (int32_t)ntohl((uint32_t)base);
                uint64_t mask;
                memcpy(&mask, recv_buf + 5, sizeof mask);
                mask = (((uint64_t)ntohl(mask & 0xffffffffu)) << 32) |
                       ntohl((uint32_t)(mask >> 32));
                printf("SENDER: Received feedback base %d (len=%zd)\n", base, n);
                fflush(stdout);
                if (base > (int32_t)min_seq) {
                    min_seq = (uint32_t)base;
                }
                int32_t top = base + 64;
                for (uint32_t seq = min_seq; seq < max_seq && (int32_t)seq <= top; seq++) {
                    struct frame_entry *entry = &frames[seq % MAX_FRAMES];
                    if (!entry->present || entry->seq != seq) continue;
                    if ((int32_t)seq <= base) {
                        entry->acked = 1;
                        continue;
                    }
                    int32_t offset = (int32_t)seq - base - 1;
                    if (offset >= 0 && offset < 64 && (mask & (1ull << offset))) {
                        entry->acked = 1;
                    }
                }
            } else {
                printf("SENDER: Received unknown feedback packet (len=%zd)\n", n);
                fflush(stdout);
            }
        }
    }

    return 0;
}
