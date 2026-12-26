// OS-independent 16-byte unified memory allocator handle (Odin-style single dispatch).
//
// Callback contract for proc_fn(ctx, op, old_mem, align, new_len): &u8:
// - Preconditions guaranteed by Allocator wrappers:
//     * `align` is always a power of two (>= 1).
//     * Alloc / AllocZeroed: old_mem.length == 0, new_len > 0.
//         Returns non-null aligned `&u8` (zeroed for AllocZeroed), or `@null(&u8)` on OOM.
//     * Resize: old_mem.length > 0, new_len > 0. In-place only (never moves address).
//         Returns `old_mem.data` (non-null) on success, or `@null(&u8)` on failure (old_mem intact).
//     * Remap: old_mem.length > 0, new_len > 0. May relocate cheaply (e.g. mremap) or resize in-place.
//         Returns non-null aligned `&u8` on success, or `@null(&u8)` if unsupported/failed (old_mem intact).
//     * Free: old_mem.length > 0, new_len == 0. Return value is ignored (return `@null(&u8)`).

@public
struct Allocator {
    @internal ctx: &Opaque,
    @internal proc_fn: &func(&Opaque, mem::AllocOp, MutSlice$[u8], usize, usize): &u8,
}

@internal
func check_alloc_align(align: usize) {
    if (!usize::is_power_of_two(align)) {
        trap(@location("Allocator alignment must be a power of two"));
    }
}

@internal
func failing_alloc_proc(
    ctx: &Opaque,
    op: mem::AllocOp,
    old_mem: MutSlice$[u8],
    align: usize,
    new_len: usize
): &u8 {
    return @null(&u8);
}

@internal
func ref_alloc_proc$[S](
    ctx: &Opaque,
    op: mem::AllocOp,
    old_mem: MutSlice$[u8],
    align: usize,
    new_len: usize
): &u8
    require S::alloc_proc(&S, mem::AllocOp, MutSlice$[u8], usize, usize): &u8
{
    return S::alloc_proc(@bitcast(&S, ctx), op, old_mem, align, new_len);
}

// =========================================================================
// Constructors & inspection
// =========================================================================

@public
func Allocator::from_raw(
    ctx: &Opaque,
    proc_fn: &func(&Opaque, mem::AllocOp, MutSlice$[u8], usize, usize): &u8
): Allocator {
    if (proc_fn == @null(&func(&Opaque, mem::AllocOp, MutSlice$[u8], usize, usize): &u8)) {
        trap(@location("Allocator::from_raw requires non-null proc_fn"));
    }
    return Allocator{
        ctx = ctx,
        proc_fn = proc_fn,
    };
}

@public
func Allocator::from_ref$[S](impl: &S): Allocator
    require S::alloc_proc(&S, mem::AllocOp, MutSlice$[u8], usize, usize): &u8
{
    return Allocator{
        ctx = @bitcast(&Opaque, impl),
        proc_fn = ref_alloc_proc$[S],
    };
}

@public
func Allocator::failing(): Allocator {
    return Allocator{
        ctx = @null(&Opaque),
        proc_fn = failing_alloc_proc,
    };
}

@public
func Allocator::context(a: Allocator): &Opaque {
    return a.ctx;
}

// =========================================================================
// Raw byte-level operations (explicit power-of-two `align: usize`)
// =========================================================================

@public
func Allocator::raw_alloc(a: Allocator, len: usize, align: usize): Result$[MutSlice$[u8], Error] {
    check_alloc_align(align);
    if (len == 0u) {
        return Result$[MutSlice$[u8], Error]::Ok{ MutSlice$[u8]::empty() };
    }
    let proc = a.proc_fn;
    let ptr = proc(a.ctx, mem::AllocOp::Alloc, MutSlice$[u8]::empty(), align, len);
    if (ptr == @null(&u8)) {
        return Result$[MutSlice$[u8], Error]::Err{ Error::new(ErrorKind::OutOfMemory) };
    }
    return Result$[MutSlice$[u8], Error]::Ok{ MutSlice$[u8]{ data = ptr, length = len } };
}

@public
func Allocator::raw_alloc_zeroed(a: Allocator, len: usize, align: usize): Result$[MutSlice$[u8], Error] {
    check_alloc_align(align);
    if (len == 0u) {
        return Result$[MutSlice$[u8], Error]::Ok{ MutSlice$[u8]::empty() };
    }
    let proc = a.proc_fn;
    let ptr = proc(a.ctx, mem::AllocOp::AllocZeroed, MutSlice$[u8]::empty(), align, len);
    if (ptr == @null(&u8)) {
        return Result$[MutSlice$[u8], Error]::Err{ Error::new(ErrorKind::OutOfMemory) };
    }
    return Result$[MutSlice$[u8], Error]::Ok{ MutSlice$[u8]{ data = ptr, length = len } };
}

@public
func Allocator::raw_resize(a: Allocator, buf: MutSlice$[u8], align: usize, new_len: usize): bool {
    check_alloc_align(align);
    if (buf.length == 0u) {
        return new_len == 0u;
    }
    if (new_len == 0u) {
        Allocator::raw_free(a, buf, align);
        return true;
    }
    if (new_len == buf.length) {
        return true;
    }
    let proc = a.proc_fn;
    return proc(a.ctx, mem::AllocOp::Resize, buf, align, new_len) != @null(&u8);
}

@public
func Allocator::raw_remap(a: Allocator, buf: MutSlice$[u8], align: usize, new_len: usize): Option$[MutSlice$[u8]] {
    check_alloc_align(align);
    if (buf.length == 0u) {
        if (new_len == 0u) {
            return Option$[MutSlice$[u8]]::Some{ MutSlice$[u8]::empty() };
        }
        return Option$[MutSlice$[u8]]::None;
    }
    if (new_len == 0u) {
        Allocator::raw_free(a, buf, align);
        return Option$[MutSlice$[u8]]::Some{ MutSlice$[u8]::empty() };
    }
    if (new_len == buf.length) {
        return Option$[MutSlice$[u8]]::Some{ buf };
    }
    let proc = a.proc_fn;
    let ptr = proc(a.ctx, mem::AllocOp::Remap, buf, align, new_len);
    if (ptr == @null(&u8)) {
        return Option$[MutSlice$[u8]]::None;
    }
    return Option$[MutSlice$[u8]]::Some{ MutSlice$[u8]{ data = ptr, length = new_len } };
}

@public
func Allocator::raw_realloc(a: Allocator, buf: MutSlice$[u8], align: usize, new_len: usize): Result$[MutSlice$[u8], Error] {
    check_alloc_align(align);
    if (buf.length == 0u) {
        return Allocator::raw_alloc(a, new_len, align);
    }
    if (new_len == 0u) {
        Allocator::raw_free(a, buf, align);
        return Result$[MutSlice$[u8], Error]::Ok{ MutSlice$[u8]::empty() };
    }
    if (new_len == buf.length) {
        return Result$[MutSlice$[u8], Error]::Ok{ buf };
    }
    let proc = a.proc_fn;
    let remapped = proc(a.ctx, mem::AllocOp::Remap, buf, align, new_len);
    if (remapped != @null(&u8)) {
        return Result$[MutSlice$[u8], Error]::Ok{ MutSlice$[u8]{ data = remapped, length = new_len } };
    }
    let fresh_res = Allocator::raw_alloc(a, new_len, align);
    if (fresh_res is Result$[MutSlice$[u8], Error]::Err) {
        return fresh_res;
    }
    let fresh = fresh_res as Result$[MutSlice$[u8], Error]::Ok;
    let copy_len = @var(buf.length);
    if (new_len < *copy_len) {
        set copy_len = new_len;
    }
    MutSlice$[u8]::copy_from(
        MutSlice$[u8]::subslice(fresh, 0u, *copy_len),
        Slice$[u8]{ data = buf.data, length = *copy_len }
    );
    Allocator::raw_free(a, buf, align);
    return Result$[MutSlice$[u8], Error]::Ok{ fresh };
}

@public
func Allocator::raw_free(a: Allocator, buf: MutSlice$[u8], align: usize) {
    check_alloc_align(align);
    if (buf.length == 0u) {
        return;
    }
    let proc = a.proc_fn;
    proc(a.ctx, mem::AllocOp::Free, buf, align, 0u);
}

// =========================================================================
// Typed generic operations (automatic @sizeof(T) and @alignof(T))
// =========================================================================

@public
func Allocator::create$[T](a: Allocator): Result$[&T, Error] {
    if (@sizeof(T) == 0u) {
        return Result$[&T, Error]::Ok{ @bitcast(&T, @alignof(T)) };
    }
    let res = Allocator::raw_alloc(a, @sizeof(T), @alignof(T));
    if (res is Result$[MutSlice$[u8], Error]::Err) {
        return Result$[&T, Error]::Err{ res as Result$[MutSlice$[u8], Error]::Err };
    }
    let raw = res as Result$[MutSlice$[u8], Error]::Ok;
    return Result$[&T, Error]::Ok{ @bitcast(&T, raw.data) };
}

@public
func Allocator::create_zeroed$[T](a: Allocator): Result$[&T, Error] {
    if (@sizeof(T) == 0u) {
        return Result$[&T, Error]::Ok{ @bitcast(&T, @alignof(T)) };
    }
    let res = Allocator::raw_alloc_zeroed(a, @sizeof(T), @alignof(T));
    if (res is Result$[MutSlice$[u8], Error]::Err) {
        return Result$[&T, Error]::Err{ res as Result$[MutSlice$[u8], Error]::Err };
    }
    let raw = res as Result$[MutSlice$[u8], Error]::Ok;
    return Result$[&T, Error]::Ok{ @bitcast(&T, raw.data) };
}

@public
func Allocator::create_init$[T](a: Allocator, value: T): Result$[&T, Error] {
    let res = Allocator::create$[T](a);
    if (res is Result$[&T, Error]::Err) {
        return res;
    }
    let ptr = res as Result$[&T, Error]::Ok;
    if (@sizeof(T) > 0u) {
        set ptr = value;
    }
    return Result$[&T, Error]::Ok{ ptr };
}

@public
func Allocator::destroy$[T](a: Allocator, ptr: &T) {
    if (ptr == @null(&T) || @sizeof(T) == 0u) {
        return;
    }
    Allocator::raw_free(a, MutSlice$[u8]{ data = @bitcast(&u8, ptr), length = @sizeof(T) }, @alignof(T));
}

@public
func Allocator::alloc$[T](a: Allocator, count: usize): Result$[MutSlice$[T], Error] {
    if (count == 0u) {
        return Result$[MutSlice$[T], Error]::Ok{ MutSlice$[T]::empty() };
    }
    if (@sizeof(T) == 0u) {
        return Result$[MutSlice$[T], Error]::Ok{
            MutSlice$[T]{ data = @bitcast(&T, @alignof(T)), length = count }
        };
    }
    let total_opt = usize::checked_mul(count, @sizeof(T));
    if (total_opt is Option$[usize]::None) {
        return Result$[MutSlice$[T], Error]::Err{ Error::new(ErrorKind::OutOfMemory) };
    }
    let res = Allocator::raw_alloc(a, total_opt as Option$[usize]::Some, @alignof(T));
    if (res is Result$[MutSlice$[u8], Error]::Err) {
        return Result$[MutSlice$[T], Error]::Err{ res as Result$[MutSlice$[u8], Error]::Err };
    }
    let raw = res as Result$[MutSlice$[u8], Error]::Ok;
    return Result$[MutSlice$[T], Error]::Ok{
        MutSlice$[T]{ data = @bitcast(&T, raw.data), length = count }
    };
}

@public
func Allocator::alloc_zeroed$[T](a: Allocator, count: usize): Result$[MutSlice$[T], Error] {
    if (count == 0u) {
        return Result$[MutSlice$[T], Error]::Ok{ MutSlice$[T]::empty() };
    }
    if (@sizeof(T) == 0u) {
        return Result$[MutSlice$[T], Error]::Ok{
            MutSlice$[T]{ data = @bitcast(&T, @alignof(T)), length = count }
        };
    }
    let total_opt = usize::checked_mul(count, @sizeof(T));
    if (total_opt is Option$[usize]::None) {
        return Result$[MutSlice$[T], Error]::Err{ Error::new(ErrorKind::OutOfMemory) };
    }
    let res = Allocator::raw_alloc_zeroed(a, total_opt as Option$[usize]::Some, @alignof(T));
    if (res is Result$[MutSlice$[u8], Error]::Err) {
        return Result$[MutSlice$[T], Error]::Err{ res as Result$[MutSlice$[u8], Error]::Err };
    }
    let raw = res as Result$[MutSlice$[u8], Error]::Ok;
    return Result$[MutSlice$[T], Error]::Ok{
        MutSlice$[T]{ data = @bitcast(&T, raw.data), length = count }
    };
}

@public
func Allocator::resize$[T](a: Allocator, slice: MutSlice$[T], new_count: usize): bool {
    if (@sizeof(T) == 0u) {
        return true;
    }
    if (slice.length == 0u) {
        return new_count == 0u;
    }
    let new_bytes_opt = usize::checked_mul(new_count, @sizeof(T));
    if (new_bytes_opt is Option$[usize]::None) {
        return false;
    }
    let old_raw = MutSlice$[u8]{
        data = @bitcast(&u8, slice.data),
        length = slice.length * @sizeof(T),
    };
    return Allocator::raw_resize(a, old_raw, @alignof(T), new_bytes_opt as Option$[usize]::Some);
}

@public
func Allocator::realloc$[T](a: Allocator, slice: MutSlice$[T], new_count: usize): Result$[MutSlice$[T], Error] {
    if (new_count == 0u) {
        Allocator::free$[T](a, slice);
        return Result$[MutSlice$[T], Error]::Ok{ MutSlice$[T]::empty() };
    }
    if (@sizeof(T) == 0u) {
        return Result$[MutSlice$[T], Error]::Ok{
            MutSlice$[T]{ data = @bitcast(&T, @alignof(T)), length = new_count }
        };
    }
    let new_bytes_opt = usize::checked_mul(new_count, @sizeof(T));
    if (new_bytes_opt is Option$[usize]::None) {
        return Result$[MutSlice$[T], Error]::Err{ Error::new(ErrorKind::OutOfMemory) };
    }
    let old_raw = @var(MutSlice$[u8]::empty());
    if (slice.length > 0u) {
        set old_raw = MutSlice$[u8]{
            data = @bitcast(&u8, slice.data),
            length = slice.length * @sizeof(T),
        };
    }
    let res = Allocator::raw_realloc(
        a,
        *old_raw,
        @alignof(T),
        new_bytes_opt as Option$[usize]::Some
    );
    if (res is Result$[MutSlice$[u8], Error]::Err) {
        return Result$[MutSlice$[T], Error]::Err{ res as Result$[MutSlice$[u8], Error]::Err };
    }
    let raw = res as Result$[MutSlice$[u8], Error]::Ok;
    return Result$[MutSlice$[T], Error]::Ok{
        MutSlice$[T]{ data = @bitcast(&T, raw.data), length = new_count }
    };
}

@public
func Allocator::free$[T](a: Allocator, slice: MutSlice$[T]) {
    if (slice.length == 0u || @sizeof(T) == 0u) {
        return;
    }
    let raw = MutSlice$[u8]{
        data = @bitcast(&u8, slice.data),
        length = slice.length * @sizeof(T),
    };
    Allocator::raw_free(a, raw, @alignof(T));
}

@public
func Allocator::duplicate$[T](a: Allocator, src: Slice$[T]): Result$[MutSlice$[T], Error] {
    let res = Allocator::alloc$[T](a, src.length);
    if (res is Result$[MutSlice$[T], Error]::Err) {
        return res;
    }
    let dst = res as Result$[MutSlice$[T], Error]::Ok;
    if (src.length > 0u) {
        MutSlice$[T]::copy_from(dst, src);
    }
    return Result$[MutSlice$[T], Error]::Ok{ dst };
}
