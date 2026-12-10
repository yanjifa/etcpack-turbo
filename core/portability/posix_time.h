// SPDX-License-Identifier: Apache-2.0
// Reconstructed POSIX replacement for the Windows millisecond wall-clock API.
// Used only for elapsed-time reporting; compression arithmetic is unchanged.
#ifndef ETCPACK_POSIX_TIME_H
#define ETCPACK_POSIX_TIME_H
#include <sys/time.h>
struct _timeb {
    time_t time;
    unsigned short millitm;
};
inline int _ftime(struct _timeb* result) {
    struct timeval now;
    const int status = gettimeofday(&now, nullptr);
    result->time = now.tv_sec;
    result->millitm = static_cast<unsigned short>(now.tv_usec / 1000);
    return status;
}
#endif
