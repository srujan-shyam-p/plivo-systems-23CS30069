# System Notes

1. Our design implements a selective ARQ (Automatic Repeat reQuest) protocol in C using non-blocking UDP sockets.
2. The receiver monitors packet arrivals and periodically sends selective ACKs containing a sliding window base and a 64-bit bitmap of packets received beyond the base.
3. The sender tracks outstanding packets and retransmits unacknowledged frames until their playback deadlines are reached.
4. We recommend grading our system at a playout delay of 120 ms to ensure sufficient time for the feedback-retransmission loop to complete under moderate jitter.
5. Setting the delay lower (e.g., 40 ms) will result in retransmitted packets arriving too late, increasing the deadline miss rate.
6. The system is vulnerable to consecutive packet drops (burst losses) that exhaust the maximum retransmission limit.
7. Extremely high network delays that exceed the playout delay will also cause packet delivery failures.
