#ifndef PROMETHEUS_EVERGREEN_H
#define PROMETHEUS_EVERGREEN_H

#include <exec/types.h>

/*
 * Handoff from Prometheus.card (card_evergreen.c) to Evergreen.chip,
 * byte-copied into bi->CardData[0..] before InitChip(). CardData[14] and
 * [15] belong to the card (JAVOSOFT switch), so the record must stay within
 * 56 bytes.
 *
 * The CPU addresses and sizes are what prometheus.library (4.7+) assigned.
 * ToolTypes is the monitor icon's array, valid only during InitChip() and
 * the features call; the chip parses its own options from it.
 */

#define PROM_EVERGREEN_HANDOFF_MAGIC   0x50524d45UL /* 'PRME' */
#define PROM_EVERGREEN_HANDOFF_VERSION 1

struct PrometheusEvergreenHandoff {
    ULONG Magic;
    UWORD Version;
    UWORD DeviceId;
    APTR Board;            /* PCIBoard * of the GPU (owned by the chip) */
    APTR RegisterBase;     /* BAR2 */
    ULONG RegisterSize;
    APTR FramebufferBase;  /* BAR0 */
    ULONG FramebufferSize;
    char **ToolTypes;
};

/* features call bits, from the card's generic ToolTypes */
#define PROM_EVERGREEN_FEATURE_HWSPRITE (1UL << 1)
#define PROM_EVERGREEN_FEATURE_HWTEXT   (1UL << 2)
#define PROM_EVERGREEN_FEATURE_PLANAR   (1UL << 5)

#endif
