#include <proto/exec.h>
#include <prometheus.h>
#include <proto/prometheus.h>
#include <inline/macros.h>
#include <proto/picasso96_chip.h>

#include "card.h"
#include "prometheus_evergreen.h"

/*
 * AMD Radeon HD 5450 / Cedar family (PCI 1002:68E0-68FF) with
 * Evergreen.chip. The card only finds and claims the board and hands the
 * library-assigned addresses over (prometheus.library 4.7 sets the bus up);
 * the chip checks the PCI set-up, POSTs the GPU through its AtomBIOS and
 * programs the display itself.
 */

#define PCI_VENDOR_ATI       0x1002
#define CHIP_NAME ((CONST_STRPTR)"picasso96/Evergreen.chip")
#define EG_BAR_FB            0
#define EG_BAR_MMIO          2
#define EG_MIN_FB_SIZE       0x01000000UL
#define EG_MIN_MMIO_SIZE     0x00020000UL

static void ClearBytes(APTR memory, ULONG size)
  {
    UBYTE *byte = memory;

    while (size--) *byte++ = 0;
  }

static BOOL SupportedDevice(ULONG device)
  {
    return (device & 0xffe0) == 0x68e0; /* Cedar */
  }

static void ClearEvergreenBoardInfo(struct BoardInfo *bi)
  {
    if (!bi)
      return;
    bi->ChipBase = NULL;
    bi->RegisterBase = NULL;
    bi->MemoryBase = NULL;
    bi->MemoryIOBase = NULL;
    bi->MemorySize = 0;
    bi->MemorySpaceBase = NULL;
    bi->MemorySpaceSize = 0;
    ClearBytes(bi->CardData, sizeof(struct PrometheusEvergreenHandoff));
  }

/* Fill the handoff for a supported Cedar board; FALSE when it is not one */
static BOOL EvergreenHandoff(struct Library *PrometheusBase, PCIBoard *board,
                           struct PrometheusEvergreenHandoff *handoff)
  {
    ULONG device = 0, cls = 0;

    ClearBytes(handoff, sizeof(*handoff));
    Prm_GetBoardAttrsTags(board,
      PRM_Device, (ULONG)&device,
      PRM_Class, (ULONG)&cls,
      PRM_MemoryAddr0 + EG_BAR_MMIO, (ULONG)&handoff->RegisterBase,
      PRM_MemorySize0 + EG_BAR_MMIO, (ULONG)&handoff->RegisterSize,
      PRM_MemoryAddr0 + EG_BAR_FB, (ULONG)&handoff->FramebufferBase,
      PRM_MemorySize0 + EG_BAR_FB, (ULONG)&handoff->FramebufferSize,
      TAG_END);
    if (cls != 3 || !SupportedDevice(device) || !handoff->RegisterBase ||
        !handoff->FramebufferBase ||
        handoff->RegisterSize < EG_MIN_MMIO_SIZE ||
        handoff->FramebufferSize < EG_MIN_FB_SIZE)
      return FALSE;
    handoff->Magic = PROM_EVERGREEN_HANDOFF_MAGIC;
    handoff->Version = PROM_EVERGREEN_HANDOFF_VERSION;
    handoff->DeviceId = (UWORD)device;
    handoff->Board = board;
    return TRUE;
  }

/*
 * Early DMA arena (AllocDMAMemory before the monitor is loaded, e.g. AHI or
 * USB drivers mounted earlier in the startup): Evergreen.chip checks the
 * bus and POSTs the card (LVO -42), the arena goes at the top of the VRAM
 * the chip will later give Picasso96. InitCard keeps it there.
 */
BOOL InitEarlyEvergreenDMAMemory(struct CardBase *cb)
  {
    struct Library *SysBase = cb->cb_SysBase;
    struct Library *PrometheusBase = cb->cb_PrometheusBase;
    PCIBoard *board = NULL;

    if (cb->cb_DMAArena || !PrometheusBase || PrometheusBase->lib_Version < 2)
      return cb->cb_DMAArena != NULL;
    if (cb->cb_DMAEarlyEvergreenAttempted)
      return FALSE;
    cb->cb_DMAEarlyEvergreenAttempted = TRUE;

    while ((board = Prm_FindBoardTags(board, PRM_Vendor, PCI_VENDOR_ATI,
                                      TAG_END)) != NULL)
      {
        struct PrometheusEvergreenHandoff handoff;
        struct Library *ChipBase;
        ULONG usable;

        if (!EvergreenHandoff(PrometheusBase, board, &handoff))
          continue;
        ChipBase = OpenLibrary(CHIP_NAME, 1);
        if (!ChipBase)
          return FALSE;
        usable = ChipBase->lib_Version >= 1 && ChipBase->lib_NegSize >= 42 ?
          LP1(0x2a, ULONG, EgEarlyInit,
              struct PrometheusEvergreenHandoff *, &handoff, a0, , ChipBase) : 0;
        CloseLibrary(ChipBase);
        if (usable < EG_MIN_FB_SIZE + EARLY_DMA_SIZE ||
            usable > handoff.FramebufferSize)
          return FALSE;
        if (InitDMAMemory(cb,
              (APTR)((ULONG)handoff.FramebufferBase + usable - EARLY_DMA_SIZE),
              EARLY_DMA_SIZE, FALSE))
          {
            cb->cb_DMAEarly = TRUE;
            D(kprintf("prometheus.card: early Evergreen DMA arena $%08lx\n",
                      (LONG)cb->cb_DMAArena->dma_Base));
            return TRUE;
          }
        return FALSE;
      }
    return FALSE;
  }

BOOL InitEvergreen(struct CardBase *cb, struct BoardInfo *bi,
                     char **toolTypes)
  {
    struct Library *SysBase = cb->cb_SysBase;
    struct Library *PrometheusBase = cb->cb_PrometheusBase;
    PCIBoard *board = NULL;

    ClearEvergreenBoardInfo(bi);

    while ((board = Prm_FindBoardTags(board, PRM_Vendor, PCI_VENDOR_ATI,
                                      TAG_END)) != NULL)
      {
        struct PrometheusEvergreenHandoff handoff;
        struct ChipBase *ChipBase;

        if (!EvergreenHandoff(PrometheusBase, board, &handoff))
          continue;
        ChipBase = (struct ChipBase *)OpenLibrary(CHIP_NAME, 1);
        if (!ChipBase)
          continue;
        if (!Prm_SetBoardAttrsTags(board,
                                   PRM_BoardOwner, (ULONG)ChipBase,
                                   TAG_END))
          {
            CloseLibrary((struct Library *)ChipBase);
            continue;
          }

        handoff.ToolTypes = toolTypes;
        {
          UBYTE *source = (UBYTE *)&handoff;
          UBYTE *destination = (UBYTE *)bi->CardData;
          ULONG index;

          for (index = 0; index < sizeof(handoff); ++index)
            destination[index] = source[index];
        }

        bi->ChipBase = ChipBase;
        bi->RegisterBase = NULL;
        bi->MemoryBase = handoff.FramebufferBase;
        bi->MemoryIOBase = handoff.RegisterBase;
        bi->MemorySize = handoff.FramebufferSize;
        bi->MemorySpaceBase = bi->MemoryBase;
        bi->MemorySpaceSize = handoff.FramebufferSize;
        if (!InitChip(bi))
          {
            (void)Prm_SetBoardAttrsTags(board, PRM_BoardOwner, 0, TAG_END);
            CloseLibrary((struct Library *)ChipBase);
            ClearEvergreenBoardInfo(bi);
            continue;
          }

        return TRUE;
      }
    D(kprintf("prometheus.card: no usable Radeon HD 5450 found\n"));
    ClearEvergreenBoardInfo(bi);
    return FALSE;
  }

void AbortEvergreen(struct CardBase *cb, struct BoardInfo *bi)
  {
    struct ExecBase *SysBase = bi ? bi->ExecBase : NULL;
    struct Library *PrometheusBase = cb ? cb->cb_PrometheusBase : NULL;
    struct ChipBase *ChipBase = bi ? bi->ChipBase : NULL;
    struct PrometheusEvergreenHandoff *handoff =
      bi ? (struct PrometheusEvergreenHandoff *)bi->CardData : NULL;

    if (SysBase && ChipBase) {
      if (PrometheusBase && handoff &&
          handoff->Magic == PROM_EVERGREEN_HANDOFF_MAGIC && handoff->Board)
        (void)Prm_SetBoardAttrsTags(handoff->Board, PRM_BoardOwner, 0,
                                    TAG_END);
      CloseLibrary((struct Library *)ChipBase);
    }
    ClearEvergreenBoardInfo(bi);
  }

BOOL InitEvergreenFeatures(struct BoardInfo *bi, ULONG features)
  {
    struct ChipBase *ChipBase = bi ? bi->ChipBase : NULL;

    if (!ChipBase)
      return FALSE;
    return LP2(0x24, BOOL, InitEvergreenChipFeatures,
               struct BoardInfo *, bi, a0, ULONG, features, d0,
               , ChipBase);
  }
