// The pointer draw's block, shared by pointer.vert and pointer.frag.

#include "common.glsl"

const uint kPointerDot = 1u;
const uint kPointerBeam = 2u;
const uint kPointerRing = 4u;
const uint kPointerStar = 8u;

struct PointerDraw {
#include "abi/pointer_draw.inc"
};
DECLARE_PUSH(PointerDraw)
