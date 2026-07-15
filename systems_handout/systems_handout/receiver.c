/* RELIABLE RECEIVER (C)
 *
 * This receiver accepts media from the relay, deduplicates and delivers
 * frames to the harness player on time, and sends selective ACKs back to the
 * sender so lost packets can be retransmitted before deadlines.
 *
 * Ports (all 127.0.0.1):
 *   bind 47002  <- media from your sender, via the hostile relay
 *   send 47020  -> harness player
 *   send 47003  -> feedback to your sender, via the relay
 *
 * Env vars: T0, DURATION_S, DELAY_MS.
 */

#include <arpa/inet.h>
#include <errno.h>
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
#define ACK_PKT_BYTES 13
#define ACK_MASK_BITS 64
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
static void write_u64(unsigned char *p, uint64_t x) {
    write_u32(p, (uint32_t)(x >> 32));
    write_u32(p + 4, (uint32_t)(x & 0xffffffffu));
}

struct frame_slot {
    int received;
    uint32_t seq;
    unsigned char payload[PAYLOAD_BYTES];
};

int main(void) {
    int in_fd, out_fd;
    struct sockaddr_in in_addr = {0};
    struct sockaddr_in player_addr = {0};
    struct sockaddr_in sender_addr = {0};
    struct sockaddr_in from_addr = {0};
    socklen_t from_len = sizeof from_addr;
    struct frame_slot slots[MAX_FRAMES] = {0};
    int32_t ack_base = -1;
    uint32_t highest_seq = 0;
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
    printf("RECEIVER: Started, T0=%f, DELAY_MS=%f\n", t0, delay_ms);
    fflush(stdout);

    in_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (in_fd < 0) {
        perror("socket");
        return 1;
    }
    in_addr.sin_family = AF_INET;
    in_addr.sin_port = htons(47002);
    in_addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (bind(in_fd, (struct sockaddr *)&in_addr, sizeof in_addr) < 0) {
        perror("bind 47002");
        return 1;
    }

    out_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (out_fd < 0) {
        perror("socket");
        return 1;
    }
    player_addr.sin_family = AF_INET;
    player_addr.sin_port = htons(47020);
    player_addr.sin_addr.s_addr = inet_addr("127.0.0.1");

    sender_addr.sin_family = AF_INET;
    sender_addr.sin_port = htons(47003);
    sender_addr.sin_addr.s_addr = inet_addr("127.0.0.1");

    unsigned char recv_buf[2048];
    unsigned char ack_buf[ACK_PKT_BYTES];
    uint64_t ack_mask = 0;
    double last_ack_time = now_seconds();

    while (1) {
        double now = now_seconds();

        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(in_fd, &readfds);
        int maxfd = in_fd;

        struct timeval tv;
        double interval = 0.02;
        double elapsed = now - last_ack_time;
        if (elapsed >= interval) {
            tv.tv_sec = 0;
            tv.tv_usec = 0;
        } else {
            tv.tv_sec = 0;
            tv.tv_usec = (int)((interval - elapsed) * 1e6);
        }

        int ready = select(maxfd + 1, &readfds, NULL, NULL, &tv);
        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("select");
            break;
        }

        from_len = sizeof from_addr;
        if (FD_ISSET(in_fd, &readfds)) {
            ssize_t n = recvfrom(in_fd, recv_buf, sizeof recv_buf, 0,
                                 (struct sockaddr *)&from_addr, &from_len);
            if (n >= DATA_PKT_BYTES) {
                uint32_t seq = read_u32(recv_buf);
                unsigned char kind = recv_buf[4];
                printf("RECEIVER: Received packet seq %u, kind %d (len=%zd)\n", seq, kind, n);
                fflush(stdout);
                if (kind == 0) {
                    if (seq < MAX_FRAMES * 4u) {
                        struct frame_slot *slot = &slots[seq % MAX_FRAMES];
                        if (!slot->received || slot->seq != seq) {
                            slot->received = 1;
                            slot->seq = seq;
                            memcpy(slot->payload, recv_buf + HEADER_BYTES,
                                   PAYLOAD_BYTES);
                            if (seq > highest_seq) {
                                highest_seq = seq;
                            }
                            double deadline = t0 + delay_ms / 1000.0 +
                                              seq * FRAME_MS / 1000.0;
                            if (now <= deadline) {
                                unsigned char player_pkt[4 + PAYLOAD_BYTES];
                                write_u32(player_pkt, seq);
                                memcpy(player_pkt + 4,
                                       slot->payload, PAYLOAD_BYTES);
                                ssize_t sent = sendto(out_fd, player_pkt, 4 + PAYLOAD_BYTES, 0,
                                                      (struct sockaddr *)&player_addr,
                                                      sizeof player_addr);
                                printf("RECEIVER: Delivered seq %u to player (sent=%zd)\n", seq, sent);
                                fflush(stdout);
                            } else {
                                printf("RECEIVER: Seq %u arrived late (deadline delta=%f)\n", seq, now - deadline);
                                fflush(stdout);
                            }
                            if ((int32_t)seq <= ack_base) {
                                /* already acknowledged by base */
                            } else if ((int32_t)seq == ack_base + 1) {
                                ack_base = (int32_t)seq;
                                uint32_t next = (uint32_t)(ack_base + 1);
                                while (1) {
                                    struct frame_slot *next_slot =
                                        &slots[next % MAX_FRAMES];
                                    if (!next_slot->received ||
                                        next_slot->seq != next) {
                                        break;
                                    }
                                    ack_base = (int32_t)next;
                                    next++;
                                }
                            }
                        }
                    }
                }
            } else {
                printf("RECEIVER: Received short packet len=%zd\n", n);
                fflush(stdout);
            }
        }

        now = now_seconds();
        if (now - last_ack_time >= interval) {
            ack_mask = 0;
            for (uint32_t i = 1; i <= ACK_MASK_BITS; i++) {
                uint32_t seq = (uint32_t)(ack_base + (int32_t)i);
                struct frame_slot *slot = &slots[seq % MAX_FRAMES];
                if (slot->received && slot->seq == seq) {
                    ack_mask |= 1ull << (i - 1);
                }
            }
            ack_buf[0] = 1;
            write_u32(ack_buf + 1, (uint32_t)ack_base);
            write_u64(ack_buf + 5, ack_mask);
            sendto(out_fd, ack_buf, ACK_PKT_BYTES, 0,
                   (struct sockaddr *)&sender_addr, sizeof sender_addr);
            last_ack_time = now;
        }
    }

    return 0;
}
