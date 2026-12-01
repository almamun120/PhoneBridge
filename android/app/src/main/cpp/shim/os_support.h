/* RNNoise v0.2 includes "os_support.h" (an Opus header that RNNoise does not
 * ship) from vec.h / vec_neon.h. It needs OPUS_INLINE (in common.h) and
 * OPUS_CLEAR (defined here, same as Opus's os_support.h). */
#ifndef PB_OS_SUPPORT_SHIM_H
#define PB_OS_SUPPORT_SHIM_H
#include <string.h>
#include "common.h"
#ifndef OPUS_CLEAR
#define OPUS_CLEAR(dst, n) (memset((dst), 0, (n) * sizeof(*(dst))))
#endif
#endif
