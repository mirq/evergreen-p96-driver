#include <exec/types.h>

void *memcpy(void *destination, const void *source, unsigned long bytes);
void *memset(void *destination, int value, unsigned long bytes);

/* GCC may lower large structure copies/clears to these calls even in a
 * freestanding build. The chip intentionally does not link a C runtime. */
/* long-wise when both ends are aligned (struct clears in the draw path) */
void *memcpy(void *destination, const void *source, unsigned long bytes)
{
    UBYTE *out=(UBYTE *)destination;
    const UBYTE *in=(const UBYTE *)source;
    if (!(((ULONG)out | (ULONG)in) & 3)) {
        for (; bytes >= 4; bytes -= 4, out += 4, in += 4)
            *(ULONG *)out = *(const ULONG *)in;
    }
    while (bytes--) *out++=*in++;
    return destination;
}

void *memset(void *destination, int value, unsigned long bytes)
{
    UBYTE *out=(UBYTE *)destination;
    if (!((ULONG)out & 3)) {
        ULONG v = (UBYTE)value * 0x01010101UL;
        for (; bytes >= 4; bytes -= 4, out += 4)
            *(ULONG *)out = v;
    }
    while (bytes--) *out++=(UBYTE)value;
    return destination;
}
