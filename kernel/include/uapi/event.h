#pragma once

#include <stddef.h>
#include <stdint.h>

// NOLINTBEGIN

/// @brief Event filters
#define UAPI_EVFILT_READ (-1)
#define UAPI_EVFILT_WRITE (-2)

#define UAPI_EVFILT_SIGNAL (-6)
#define UAPI_EVFILT_TIMER (-7)

/// @brief Change flags
#define UAPI_EV_ADD (1 << 0)
#define UAPI_EV_DELETE (1 << 1)
#define UAPI_EV_ENABLE (1 << 2)
#define UAPI_EV_DISABLE (1 << 3)
#define UAPI_EV_ONESHOT (1 << 4)
#define UAPI_EV_CLEAR (1 << 5)
#define UAPI_EV_RECEIPT (1 << 6)

/// @brief Returned event flags
#define UAPI_EV_ERROR (1 << 14)
#define UAPI_EV_EOF (1 << 15)

typedef struct {
    uint64_t ident;
    int16_t filter;
    uint16_t flags;
    uint32_t fflags;
    int64_t data;
    uint64_t udata;
} uapi_kevent_t;

// NOLINTEND
