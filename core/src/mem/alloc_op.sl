// Operation tag for Odin-style single-dispatch core::Allocator callbacks.

@public
enum AllocOp: u8 {
    Alloc = 0_u8,
    AllocZeroed = 1_u8,
    Resize = 2_u8,
    Remap = 3_u8,
    Free = 4_u8,
}
