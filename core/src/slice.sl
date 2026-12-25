@public
struct Slice$[T] {
    data: &readonly T,
    length: usize,
}

@public
func Slice$[T]::empty(): Slice$[T] {
    return Slice$[T]{ data = @null(&readonly T), length = 0u };
}

@public
func Slice$[T]::from_array$[N: usize](arr: &readonly [N]T): Slice$[T] {
    return Slice$[T]{ data = arr[0u], length = N };
}

@public
func Slice$[T]::is_empty(s: Slice$[T]): bool {
    return s.length == 0u;
}

@public
func Slice$[T]::at(s: Slice$[T], index: usize): &readonly T {
    if (index >= s.length) {
        trap(@location("slice index out of bounds"));
    }
    return @offset(s.data, @itoi(isize, index));
}

@public
func Slice$[T]::subslice(s: Slice$[T], start: usize, count: usize): Slice$[T] {
    if (start > s.length || count > s.length - start) {
        trap(@location("slice subslice out of bounds"));
    }
    if (count == 0u) {
        return Slice$[T]::empty();
    }
    return Slice$[T]{
        data = @offset(s.data, @itoi(isize, start)),
        length = count,
    };
}

@public
struct MutSlice$[T] {
    data: &T,
    length: usize,
}

@public
func MutSlice$[T]::empty(): MutSlice$[T] {
    return MutSlice$[T]{ data = @null(&T), length = 0u };
}

@public
func MutSlice$[T]::from_array$[N: usize](arr: &[N]T): MutSlice$[T] {
    return MutSlice$[T]{ data = arr[0u], length = N };
}

@public
func MutSlice$[T]::is_empty(s: MutSlice$[T]): bool {
    return s.length == 0u;
}

@public
func MutSlice$[T]::at(s: MutSlice$[T], index: usize): &T {
    if (index >= s.length) {
        trap(@location("mutable slice index out of bounds"));
    }
    return @offset(s.data, @itoi(isize, index));
}

@public
func MutSlice$[T]::subslice(s: MutSlice$[T], start: usize, count: usize): MutSlice$[T] {
    if (start > s.length || count > s.length - start) {
        trap(@location("mutable slice subslice out of bounds"));
    }
    if (count == 0u) {
        return MutSlice$[T]::empty();
    }
    return MutSlice$[T]{
        data = @offset(s.data, @itoi(isize, start)),
        length = count,
    };
}

@public
func MutSlice$[T]::as_readonly(s: MutSlice$[T]): Slice$[T] {
    return Slice$[T]{ data = s.data, length = s.length };
}

@public
func MutSlice$[T]::fill(dst: MutSlice$[T], value: T) {
    let idx: &usize = @var(0u);
    while (*idx < dst.length) {
        set @offset(dst.data, @itoi(isize, *idx)) = value;
        set idx = *idx + 1u;
    }
}

@public
func MutSlice$[T]::copy_from(dst: MutSlice$[T], src: Slice$[T]) {
    if (dst.length != src.length) {
        trap(@location("slice length mismatch in copy_from"));
    }
    if (dst.length == 0u) {
        return;
    }
    let dst_addr: usize = @bitcast(usize, dst.data);
    let src_addr: usize = @bitcast(usize, src.data);
    if (dst_addr == src_addr) {
        return;
    }
    if (dst_addr < src_addr) {
        let idx: &usize = @var(0u);
        while (*idx < dst.length) {
            let offset: isize = @itoi(isize, *idx);
            set @offset(dst.data, offset) = *@offset(src.data, offset);
            set idx = *idx + 1u;
        }
    } else {
        let rem: &usize = @var(dst.length);
        while (*rem > 0u) {
            set rem = *rem - 1u;
            let offset: isize = @itoi(isize, *rem);
            set @offset(dst.data, offset) = *@offset(src.data, offset);
        }
    }
}
