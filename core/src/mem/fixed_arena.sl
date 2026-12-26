// Non-owning single-buffer bump allocator over an arbitrary MutSlice$[u8] (stack, static, or sub-allocated).

@public
struct FixedArena {
    @internal buffer: MutSlice$[u8],
    @internal pos: usize,
}

@internal
func fixed_arena_alloc(a: &FixedArena, align: usize, len: usize, zeroed: bool): &u8 {
    let buf = *(a.buffer);
    if (buf.length == 0u || buf.data == @null(&u8)) {
        return @null(&u8);
    }
    let base_addr = @bitcast(usize, buf.data);
    let cur_addr = base_addr + *(a.pos);
    let aligned_opt = usize::align_up(cur_addr, align);
    if (aligned_opt is Option$[usize]::None) {
        return @null(&u8);
    }
    let aligned_addr = aligned_opt as Option$[usize]::Some;
    let rel_start = aligned_addr - base_addr;
    if (rel_start > buf.length || len > buf.length - rel_start) {
        return @null(&u8);
    }
    set a.pos = rel_start + len;
    let ptr = @offset(buf.data, @itoi(isize, rel_start));
    if (zeroed) {
        MutSlice$[u8]::fill(MutSlice$[u8]{ data = ptr, length = len }, 0_u8);
    }
    return ptr;
}

@internal
func fixed_arena_resize(a: &FixedArena, old_mem: MutSlice$[u8], new_len: usize): &u8 {
    let buf = *(a.buffer);
    let base_addr = @bitcast(usize, buf.data);
    let mem_addr = @bitcast(usize, old_mem.data);
    let is_last = mem_addr >= base_addr && (mem_addr - base_addr) + old_mem.length == *(a.pos);
    if (new_len <= old_mem.length) {
        if (is_last) {
            set a.pos = (mem_addr - base_addr) + new_len;
        }
        return old_mem.data;
    }
    if (!is_last) {
        return @null(&u8);
    }
    let rel_start = mem_addr - base_addr;
    if (new_len > buf.length - rel_start) {
        return @null(&u8);
    }
    set a.pos = rel_start + new_len;
    return old_mem.data;
}

@internal
func fixed_arena_free(a: &FixedArena, old_mem: MutSlice$[u8]) {
    let buf = *(a.buffer);
    let base_addr = @bitcast(usize, buf.data);
    let mem_addr = @bitcast(usize, old_mem.data);
    if (mem_addr >= base_addr && (mem_addr - base_addr) + old_mem.length == *(a.pos)) {
        set a.pos = mem_addr - base_addr;
    }
}

@internal
func fixed_arena_proc(
    ctx: &Opaque,
    op: AllocOp,
    old_mem: MutSlice$[u8],
    align: usize,
    new_len: usize
): &u8 {
    let a = @bitcast(&FixedArena, ctx);
    if (op == AllocOp::Alloc) {
        return fixed_arena_alloc(a, align, new_len, false);
    }
    if (op == AllocOp::AllocZeroed) {
        return fixed_arena_alloc(a, align, new_len, true);
    }
    if (op == AllocOp::Resize || op == AllocOp::Remap) {
        return fixed_arena_resize(a, old_mem, new_len);
    }
    if (op == AllocOp::Free) {
        fixed_arena_free(a, old_mem);
    }
    return @null(&u8);
}

@public
func FixedArena::from_slice(buf: MutSlice$[u8]): FixedArena {
    return FixedArena{
        buffer = buf,
        pos = 0u,
    };
}

@public
func FixedArena::allocator(a: &FixedArena): Allocator {
    return Allocator::from_raw(@bitcast(&Opaque, a), fixed_arena_proc);
}

@public
func FixedArena::reset(a: &FixedArena) {
    set a.pos = 0u;
}

@public
func FixedArena::used(a: &readonly FixedArena): usize {
    return *(a.pos);
}

@public
func FixedArena::capacity(a: &readonly FixedArena): usize {
    return (*(a.buffer)).length;
}

@public
func FixedArena::remaining(a: &readonly FixedArena): usize {
    return (*(a.buffer)).length - *(a.pos);
}
