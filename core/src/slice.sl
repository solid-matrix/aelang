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
func Slice$[T]::format(w: &io::Writer, s: Slice$[T], spec: String): Status$[Error]
    require T::format(&io::Writer, T, String): Status$[Error]
{
    if (spec.length != 0u) {
        return Status$[Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    let st_open = io::Writer::write_byte(w, 91_u8); // '['
    if (Status$[Error]::is_err(st_open)) { return st_open; }
    let idx = @var(0u);
    while (*idx < s.length) {
        if (*idx > 0u) {
            let st_sep = io::Writer::write_string(w, ", ");
            if (Status$[Error]::is_err(st_sep)) { return st_sep; }
        }
        let st_el = T::format(w, *@offset(s.data, @itoi(isize, *idx)), "");
        if (Status$[Error]::is_err(st_el)) { return st_el; }
        set idx = *idx + 1u;
    }
    return io::Writer::write_byte(w, 93_u8); // ']'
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
    let idx = @var(0u);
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
    let dst_addr = @bitcast(usize, dst.data);
    let src_addr = @bitcast(usize, src.data);
    if (dst_addr == src_addr) {
        return;
    }
    if (dst_addr < src_addr) {
        let idx = @var(0u);
        while (*idx < dst.length) {
            let offset = @itoi(isize, *idx);
            set @offset(dst.data, offset) = *@offset(src.data, offset);
            set idx = *idx + 1u;
        }
    } else {
        let rem = @var(dst.length);
        while (*rem > 0u) {
            set rem = *rem - 1u;
            let offset = @itoi(isize, *rem);
            set @offset(dst.data, offset) = *@offset(src.data, offset);
        }
    }
}

@public
func MutSlice$[T]::format(w: &io::Writer, s: MutSlice$[T], spec: String): Status$[Error]
    require T::format(&io::Writer, T, String): Status$[Error]
{
    return Slice$[T]::format(w, MutSlice$[T]::as_readonly(s), spec);
}
