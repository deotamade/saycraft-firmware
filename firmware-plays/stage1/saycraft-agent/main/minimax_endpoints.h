/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <string.h>

/* Keep HTTP, speech and image downloads on the platform that issued the key. */
#if defined(SAYCRAFT_JS_FIRMWARE) && !defined(SAYCRAFT_MINIMAX_CN)
#define SAYCRAFT_MINIMAX_HTTP "https://api.minimax.io"
#define SAYCRAFT_MINIMAX_TTS "wss://api-uw.minimax.io/ws/v1/t2a_v2_bidi"
#define SAYCRAFT_MINIMAX_IMAGE_HOST "hailuo-image-algeng-data-us.oss-us-east-1.aliyuncs.com"
#define SAYCRAFT_MINIMAX_ALLOW_HTTP_IMAGE 1
#else
#ifdef SAYCRAFT_MINIMAX_CN
#define SAYCRAFT_MINIMAX_HTTP "https://api.minimax.cn"
#else
#define SAYCRAFT_MINIMAX_HTTP "https://api.minimaxi.com"
#endif
#define SAYCRAFT_MINIMAX_TTS "wss://api.minimax.cn/ws/v1/t2a_v2_bidi"
#define SAYCRAFT_MINIMAX_IMAGE_HOST "hailuo-image-algeng-data.oss-cn-wulanchabu.aliyuncs.com"
#endif

#define SAYCRAFT_MINIMAX_IMAGE_BASE "https://" SAYCRAFT_MINIMAX_IMAGE_HOST "/"

/**
 * Extracts the path and query for a cover on the target's official image CDN.
 * @param url Image address returned by MiniMax.
 * @returns Borrowed suffix for an HTTPS download, or NULL for an unsupported URL.
 */
static inline const char *saycraft_minimax_cover_path(const char *url)
{
    if (!strncmp(url, SAYCRAFT_MINIMAX_IMAGE_BASE, sizeof(SAYCRAFT_MINIMAX_IMAGE_BASE) - 1))
        return url + sizeof(SAYCRAFT_MINIMAX_IMAGE_BASE) - 1;
#ifdef SAYCRAFT_MINIMAX_ALLOW_HTTP_IMAGE
    /* The international image API can return an HTTP URL signed for the same HTTPS path. */
    static const char http_base[] = "http://" SAYCRAFT_MINIMAX_IMAGE_HOST "/";
    if (!strncmp(url, http_base, sizeof(http_base) - 1)) return url + sizeof(http_base) - 1;
#endif
    return NULL;
}
