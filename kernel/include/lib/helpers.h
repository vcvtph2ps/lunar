#pragma once

// NOLINTBEGIN
#if defined(__clang__)
#define ATOMIC [[clang::annotate("atomic_only")]]
#define ATOMIC_PARAM [[clang::annotate("atomic_only_param")]]
#elif defined(__GNUC__)
#define ATOMIC
#define ATOMIC_PARAM
#endif

#define ATOMIC_ACQUIRE __ATOMIC_ACQUIRE
#define ATOMIC_RELEASE __ATOMIC_RELEASE
#define ATOMIC_RELAXED __ATOMIC_RELAXED
#define ATOMIC_ACQ_REL __ATOMIC_ACQ_REL
#define ATOMIC_SEQ_CST __ATOMIC_SEQ_CST

#define ATOMIC_XCHG(OBJ, VAL, ORDER) __atomic_exchange_n((OBJ), (VAL), ORDER)
#define ATOMIC_LOAD(OBJ, ORDER) __atomic_load_n((OBJ), ORDER)
#define ATOMIC_STORE(OBJ, VAL, ORDER) __atomic_store_n((OBJ), (VAL), ORDER)
#define ATOMIC_LOAD_ADD(OBJ, VAL, ORDER) __atomic_fetch_add((OBJ), (VAL), ORDER)
#define ATOMIC_LOAD_SUB(OBJ, VAL, ORDER) __atomic_fetch_sub((OBJ), (VAL), ORDER)

#define ATOMIC_COMPARE_EXCHANGE_WEAK(OBJ, EXPECTED, DESIRED, SUCCESS_ORDER, FAILURE_ORDER) __atomic_compare_exchange_n((OBJ), (EXPECTED), (DESIRED), true, (SUCCESS_ORDER), (FAILURE_ORDER))
#define ATOMIC_COMPARE_EXCHANGE_STRONG(OBJ, EXPECTED, DESIRED, SUCCESS_ORDER, FAILURE_ORDER) __atomic_compare_exchange_n((OBJ), (EXPECTED), (DESIRED), false, (SUCCESS_ORDER), (FAILURE_ORDER))

#if defined(__clang__)
#define DO_PRAGMA(x) _Pragma(#x)
#define DIAG_PUSH DO_PRAGMA(clang diagnostic push)
#define DIAG_POP DO_PRAGMA(clang diagnostic pop)
#define DIAG_IGNORE(x) DO_PRAGMA(clang diagnostic ignored x)

#define DIAG_IGNORE_CLANG_ONLY(x) DIAG_IGNORE(x)
#elif defined(__GNUC__)
#define DO_PRAGMA(x) _Pragma(#x)
#define DIAG_PUSH DO_PRAGMA(GCC diagnostic push)
#define DIAG_POP DO_PRAGMA(GCC diagnostic pop)
#define DIAG_IGNORE(x) DO_PRAGMA(GCC diagnostic ignored x)

#define DIAG_IGNORE_CLANG_ONLY(x)
#endif

/// @brief Count leading zeros
/// @note: Passing 0 is undefined behaviour
#define COUNT_LEADING_ZEROS(x) __builtin_clzll((x))

/// @brief Count trailing zeros
/// @note: Passing 0 is undefined behaviour
#define COUNT_TRAILING_ZEROS(x) __builtin_ctzll((x))

/**
 * @brief Get the container of a child struct
 * @param PTR Pointer to the child struct
 * @param TYPE Type of the container
 * @param MEMBER Name of the child member in the container
 */
#define CONTAINER_OF(PTR, TYPE, MEMBER)                                                                                               \
    ({                                                                                                                                \
        static_assert(__builtin_types_compatible_p(typeof(((TYPE*) 0)->MEMBER), typeof(*PTR)), "member type does not match pointer"); \
        (TYPE*) (((uintptr_t) (PTR)) - __builtin_offsetof(TYPE, MEMBER));                                                             \
    })
// NOLINTEND
