// OS-independent unified buffered input interface (io::Reader) and stream copy.

@public
struct Reader {
    @internal buf_ptr: &u8,
    @internal ro_ptr: &readonly u8,
    @internal cap: usize,
    @internal pos: usize,
    @internal end: usize,
    @internal ctx: usize,
    @internal fill_fn: &func(&Reader, MutSlice$[u8]): Result$[usize, Error],
    @internal fixed: bool,
}

@internal
func eof_fill(r: &Reader, dst: MutSlice$[u8]): Result$[usize, Error] {
    return Result$[usize, Error]::Ok{ 0u };
}

@internal
func ref_fill$[S](r: &Reader, dst: MutSlice$[u8]): Result$[usize, Error]
    require S::read(&S, MutSlice$[u8]): Result$[usize, Error]
{
    let src = @bitcast(&S, *(r.ctx));
    return S::read(src, dst);
}

@internal
func reader_fill_once(r: &Reader, dst: MutSlice$[u8]): Result$[usize, Error] {
    while (true) {
        let res = (*(r.fill_fn))(r, dst);
        if (res is Result$[usize, Error]::Err) {
            let err = res as Result$[usize, Error]::Err;
            if (err.kind == ErrorKind::Interrupted) {
                continue;
            }
            return Result$[usize, Error]::Err{ err };
        }
        return res;
    }
    return Result$[usize, Error]::Ok{ 0u };
}

@internal
func reader_rebase(r: &Reader) {
    let cur_pos = *(r.pos);
    let cur_end = *(r.end);
    if (cur_pos == 0u) {
        return;
    }
    if (cur_pos >= cur_end) {
        set r.pos = 0u;
        set r.end = 0u;
        return;
    }
    let rem = cur_end - cur_pos;
    let buf = MutSlice$[u8]{ data = *(r.buf_ptr), length = *(r.cap) };
    let dst = MutSlice$[u8]::subslice(buf, 0u, rem);
    let src = Slice$[u8]{
        data = @offset(*(r.buf_ptr), @itoi(isize, cur_pos)),
        length = rem,
    };
    MutSlice$[u8]::copy_from(dst, src);
    set r.pos = 0u;
    set r.end = rem;
}

@public
func Reader::from_raw(
    buffer: MutSlice$[u8],
    ctx: usize,
    fill_fn: &func(&Reader, MutSlice$[u8]): Result$[usize, Error]
): Reader {
    if (fill_fn == @null(&func(&Reader, MutSlice$[u8]): Result$[usize, Error])) {
        trap(@location("io::Reader::from_raw requires non-null fill_fn"));
    }
    return Reader{
        buf_ptr = buffer.data,
        ro_ptr = buffer.data,
        cap = buffer.length,
        pos = 0u,
        end = 0u,
        ctx = ctx,
        fill_fn = fill_fn,
        fixed = false,
    };
}

@public
func Reader::from_slice(src: Slice$[u8]): Reader {
    return Reader{
        buf_ptr = @null(&u8),
        ro_ptr = src.data,
        cap = 0u,
        pos = 0u,
        end = src.length,
        ctx = 0u,
        fill_fn = eof_fill,
        fixed = true,
    };
}

@public
func Reader::from_string(s: String): Reader {
    return Reader::from_slice(String::as_bytes(s));
}

@public
func Reader::empty(): Reader {
    return Reader::from_slice(Slice$[u8]::empty());
}

@public
func Reader::from_ref$[S](source: &S, buffer: MutSlice$[u8]): Reader
    require S::read(&S, MutSlice$[u8]): Result$[usize, Error]
{
    return Reader{
        buf_ptr = buffer.data,
        ro_ptr = buffer.data,
        cap = buffer.length,
        pos = 0u,
        end = 0u,
        ctx = @bitcast(usize, source),
        fill_fn = ref_fill$[S],
        fixed = false,
    };
}

@public
func Reader::context(r: &readonly Reader): usize {
    return *(r.ctx);
}

@public
func Reader::capacity(r: &readonly Reader): usize {
    return *(r.cap);
}

@public
func Reader::buffered(r: &readonly Reader): Slice$[u8] {
    let cur_pos = *(r.pos);
    let cur_end = *(r.end);
    if (cur_pos >= cur_end) {
        return Slice$[u8]::empty();
    }
    return Slice$[u8]{
        data = @offset(*(r.ro_ptr), @itoi(isize, cur_pos)),
        length = cur_end - cur_pos,
    };
}

@public
func Reader::consume(r: &Reader, count: usize) {
    let cur_pos = *(r.pos);
    let cur_end = *(r.end);
    let avail = cur_end - cur_pos;
    if (count >= avail) {
        if (*(r.fixed)) {
            set r.pos = cur_end;
        } else {
            set r.pos = 0u;
            set r.end = 0u;
        }
        return;
    }
    set r.pos = cur_pos + count;
}

@public
func Reader::peek(r: &Reader): Result$[Slice$[u8], Error] {
    if (*(r.pos) < *(r.end)) {
        return Result$[Slice$[u8], Error]::Ok{ Reader::buffered(r) };
    }
    if (*(r.fixed)) {
        return Result$[Slice$[u8], Error]::Ok{ Slice$[u8]::empty() };
    }
    let cap = *(r.cap);
    if (cap == 0u) {
        return Result$[Slice$[u8], Error]::Err{ Error::new(ErrorKind::BufferTooSmall) };
    }
    set r.pos = 0u;
    set r.end = 0u;
    let dst = MutSlice$[u8]{ data = *(r.buf_ptr), length = cap };
    let res = reader_fill_once(r, dst);
    if (res is Result$[usize, Error]::Err) {
        return Result$[Slice$[u8], Error]::Err{ res as Result$[usize, Error]::Err };
    }
    let got = res as Result$[usize, Error]::Ok;
    set r.end = got;
    return Result$[Slice$[u8], Error]::Ok{ Reader::buffered(r) };
}

@public
func Reader::peek_exact(r: &Reader, n: usize): Result$[Slice$[u8], Error] {
    if (n == 0u) {
        return Result$[Slice$[u8], Error]::Ok{ Slice$[u8]::empty() };
    }
    while (*(r.end) - *(r.pos) < n) {
        if (*(r.fixed)) {
            return Result$[Slice$[u8], Error]::Err{ Error::new(ErrorKind::UnexpectedEof) };
        }
        let cap = *(r.cap);
        if (n > cap) {
            return Result$[Slice$[u8], Error]::Err{ Error::new(ErrorKind::BufferTooSmall) };
        }
        if (cap - *(r.pos) < n) {
            reader_rebase(r);
        }
        let cur_end = *(r.end);
        let dst = MutSlice$[u8]{
            data = @offset(*(r.buf_ptr), @itoi(isize, cur_end)),
            length = cap - cur_end,
        };
        let res = reader_fill_once(r, dst);
        if (res is Result$[usize, Error]::Err) {
            return Result$[Slice$[u8], Error]::Err{ res as Result$[usize, Error]::Err };
        }
        let got = res as Result$[usize, Error]::Ok;
        if (got == 0u) {
            return Result$[Slice$[u8], Error]::Err{ Error::new(ErrorKind::UnexpectedEof) };
        }
        set r.end = cur_end + got;
    }
    return Result$[Slice$[u8], Error]::Ok{
        Slice$[u8]{
            data = @offset(*(r.ro_ptr), @itoi(isize, *(r.pos))),
            length = n,
        }
    };
}

@public
func Reader::take(r: &Reader, n: usize): Result$[Slice$[u8], Error] {
    let res = Reader::peek_exact(r, n);
    if (res is Result$[Slice$[u8], Error]::Err) {
        return res;
    }
    let slice = res as Result$[Slice$[u8], Error]::Ok;
    set r.pos = *(r.pos) + n;
    return Result$[Slice$[u8], Error]::Ok{ slice };
}

@public
func Reader::take_byte(r: &Reader): Result$[u8, Error] {
    let cur_pos = *(r.pos);
    if (cur_pos < *(r.end)) {
        let b = *@offset(*(r.ro_ptr), @itoi(isize, cur_pos));
        set r.pos = cur_pos + 1u;
        return Result$[u8, Error]::Ok{ b };
    }
    if (*(r.fixed)) {
        return Result$[u8, Error]::Err{ Error::new(ErrorKind::EndOfStream) };
    }
    let cap = *(r.cap);
    if (cap == 0u) {
        let one = @var_uninit([1u]u8);
        let res0 = reader_fill_once(r, MutSlice$[u8]::from_array$[1u](one));
        if (res0 is Result$[usize, Error]::Err) {
            return Result$[u8, Error]::Err{ res0 as Result$[usize, Error]::Err };
        }
        let got0 = res0 as Result$[usize, Error]::Ok;
        if (got0 == 0u) {
            return Result$[u8, Error]::Err{ Error::new(ErrorKind::EndOfStream) };
        }
        return Result$[u8, Error]::Ok{ *(one[0u]) };
    }
    set r.pos = 0u;
    set r.end = 0u;
    let dst = MutSlice$[u8]{ data = *(r.buf_ptr), length = cap };
    let res = reader_fill_once(r, dst);
    if (res is Result$[usize, Error]::Err) {
        return Result$[u8, Error]::Err{ res as Result$[usize, Error]::Err };
    }
    let got = res as Result$[usize, Error]::Ok;
    if (got == 0u) {
        return Result$[u8, Error]::Err{ Error::new(ErrorKind::EndOfStream) };
    }
    let b = *(*(r.buf_ptr));
    set r.pos = 1u;
    set r.end = got;
    return Result$[u8, Error]::Ok{ b };
}

@public
func Reader::take_until(r: &Reader, delim: u8): Result$[Slice$[u8], Error] {
    let scan_from = @var(*(r.pos));
    while (true) {
        let cur_end = *(r.end);
        let i = @var(*scan_from);
        while (*i < cur_end) {
            if (*@offset(*(r.ro_ptr), @itoi(isize, *i)) == delim) {
                let start = *(r.pos);
                let len = *i - start;
                set r.pos = *i + 1u;
                if (len == 0u) {
                    return Result$[Slice$[u8], Error]::Ok{ Slice$[u8]::empty() };
                }
                return Result$[Slice$[u8], Error]::Ok{
                    Slice$[u8]{ data = @offset(*(r.ro_ptr), @itoi(isize, start)), length = len }
                };
            }
            set i = *i + 1u;
        }
        if (*(r.fixed)) {
            let start = *(r.pos);
            if (start >= cur_end) {
                return Result$[Slice$[u8], Error]::Err{ Error::new(ErrorKind::EndOfStream) };
            }
            set r.pos = cur_end;
            return Result$[Slice$[u8], Error]::Ok{
                Slice$[u8]{ data = @offset(*(r.ro_ptr), @itoi(isize, start)), length = cur_end - start }
            };
        }
        let cap = *(r.cap);
        if (cap == 0u) {
            return Result$[Slice$[u8], Error]::Err{ Error::new(ErrorKind::BufferTooSmall) };
        }
        if (cur_end == cap) {
            if (*(r.pos) > 0u) {
                reader_rebase(r);
            } else {
                return Result$[Slice$[u8], Error]::Err{ Error::new(ErrorKind::BufferTooSmall) };
            }
        }
        let fill_start = *(r.end);
        set scan_from = fill_start;
        let dst = MutSlice$[u8]{
            data = @offset(*(r.buf_ptr), @itoi(isize, fill_start)),
            length = cap - fill_start,
        };
        let res = reader_fill_once(r, dst);
        if (res is Result$[usize, Error]::Err) {
            return Result$[Slice$[u8], Error]::Err{ res as Result$[usize, Error]::Err };
        }
        let got = res as Result$[usize, Error]::Ok;
        if (got == 0u) {
            let start = *(r.pos);
            let fin_end = *(r.end);
            if (start >= fin_end) {
                return Result$[Slice$[u8], Error]::Err{ Error::new(ErrorKind::EndOfStream) };
            }
            set r.pos = fin_end;
            return Result$[Slice$[u8], Error]::Ok{
                Slice$[u8]{ data = @offset(*(r.ro_ptr), @itoi(isize, start)), length = fin_end - start }
            };
        }
        set r.end = fill_start + got;
    }
    return Result$[Slice$[u8], Error]::Err{ Error::new(ErrorKind::EndOfStream) };
}

@public
func Reader::take_line(r: &Reader): Result$[String, Error] {
    let res = Reader::take_until(r, 10_u8);
    if (res is Result$[Slice$[u8], Error]::Err) {
        return Result$[String, Error]::Err{ res as Result$[Slice$[u8], Error]::Err };
    }
    let bytes = res as Result$[Slice$[u8], Error]::Ok;
    let out_len = @var(bytes.length);
    if (*out_len > 0u && *@offset(bytes.data, @itoi(isize, *out_len - 1u)) == 13_u8) {
        set out_len = *out_len - 1u;
    }
    if (*out_len == 0u) {
        return Result$[String, Error]::Ok{ String::empty() };
    }
    return Result$[String, Error]::Ok{
        String{ data = bytes.data, length = *out_len }
    };
}

@public
func Reader::skip_while(r: &Reader, pred: &func(u8): bool): Result$[usize, Error] {
    let skipped = @var(0u);
    while (true) {
        let peek_res = Reader::peek(r);
        if (peek_res is Result$[Slice$[u8], Error]::Err) {
            return Result$[usize, Error]::Err{ peek_res as Result$[Slice$[u8], Error]::Err };
        }
        let avail = peek_res as Result$[Slice$[u8], Error]::Ok;
        if (avail.length == 0u) {
            return Result$[usize, Error]::Ok{ *skipped };
        }
        let i = @var(0u);
        while (*i < avail.length && pred(*@offset(avail.data, @itoi(isize, *i)))) {
            set i = *i + 1u;
        }
        Reader::consume(r, *i);
        set skipped = *skipped + *i;
        if (*i < avail.length) {
            return Result$[usize, Error]::Ok{ *skipped };
        }
    }
    return Result$[usize, Error]::Ok{ *skipped };
}

@public
func Reader::take_while(r: &Reader, pred: &func(u8): bool): Result$[Slice$[u8], Error] {
    let scan_from = @var(*(r.pos));
    while (true) {
        let cur_end = *(r.end);
        let i = @var(*scan_from);
        while (*i < cur_end && pred(*@offset(*(r.ro_ptr), @itoi(isize, *i)))) {
            set i = *i + 1u;
        }
        if (*i < cur_end) {
            let start = *(r.pos);
            let len = *i - start;
            set r.pos = *i;
            if (len == 0u) {
                return Result$[Slice$[u8], Error]::Ok{ Slice$[u8]::empty() };
            }
            return Result$[Slice$[u8], Error]::Ok{
                Slice$[u8]{ data = @offset(*(r.ro_ptr), @itoi(isize, start)), length = len }
            };
        }
        if (*(r.fixed)) {
            let start = *(r.pos);
            let len = cur_end - start;
            set r.pos = cur_end;
            if (len == 0u) {
                return Result$[Slice$[u8], Error]::Ok{ Slice$[u8]::empty() };
            }
            return Result$[Slice$[u8], Error]::Ok{
                Slice$[u8]{ data = @offset(*(r.ro_ptr), @itoi(isize, start)), length = len }
            };
        }
        let cap = *(r.cap);
        if (cap == 0u) {
            return Result$[Slice$[u8], Error]::Err{ Error::new(ErrorKind::BufferTooSmall) };
        }
        if (cur_end == cap) {
            if (*(r.pos) > 0u) {
                reader_rebase(r);
            } else {
                return Result$[Slice$[u8], Error]::Err{ Error::new(ErrorKind::BufferTooSmall) };
            }
        }
        let fill_start = *(r.end);
        set scan_from = fill_start;
        let dst = MutSlice$[u8]{
            data = @offset(*(r.buf_ptr), @itoi(isize, fill_start)),
            length = cap - fill_start,
        };
        let res = reader_fill_once(r, dst);
        if (res is Result$[usize, Error]::Err) {
            return Result$[Slice$[u8], Error]::Err{ res as Result$[usize, Error]::Err };
        }
        let got = res as Result$[usize, Error]::Ok;
        if (got == 0u) {
            let start = *(r.pos);
            let fin_end = *(r.end);
            let len = fin_end - start;
            set r.pos = fin_end;
            if (len == 0u) {
                return Result$[Slice$[u8], Error]::Ok{ Slice$[u8]::empty() };
            }
            return Result$[Slice$[u8], Error]::Ok{
                Slice$[u8]{ data = @offset(*(r.ro_ptr), @itoi(isize, start)), length = len }
            };
        }
        set r.end = fill_start + got;
    }
    return Result$[Slice$[u8], Error]::Ok{ Slice$[u8]::empty() };
}

@public
func Reader::parse_line$[T](r: &Reader, spec: String): Result$[T, Error]
    require T::parse(String, String): Result$[T, Error]
{
    let res = Reader::take_line(r);
    if (res is Result$[String, Error]::Err) {
        return Result$[T, Error]::Err{ res as Result$[String, Error]::Err };
    }
    return T::parse(res as Result$[String, Error]::Ok, spec);
}

@public
func Reader::parse_until$[T](r: &Reader, delim: u8, spec: String): Result$[T, Error]
    require T::parse(String, String): Result$[T, Error]
{
    let res = Reader::take_until(r, delim);
    if (res is Result$[Slice$[u8], Error]::Err) {
        return Result$[T, Error]::Err{ res as Result$[Slice$[u8], Error]::Err };
    }
    return T::parse(String::from_bytes(res as Result$[Slice$[u8], Error]::Ok), spec);
}

@public
func Reader::read(r: &Reader, dst: MutSlice$[u8]): Result$[usize, Error] {
    if (dst.length == 0u) {
        return Result$[usize, Error]::Ok{ 0u };
    }
    let cur_pos = *(r.pos);
    let cur_end = *(r.end);
    if (cur_pos < cur_end) {
        let avail = cur_end - cur_pos;
        let take_n = @var(dst.length);
        if (*take_n > avail) {
            set take_n = avail;
        }
        let out_slice = MutSlice$[u8]::subslice(dst, 0u, *take_n);
        let in_slice = Slice$[u8]{
            data = @offset(*(r.ro_ptr), @itoi(isize, cur_pos)),
            length = *take_n,
        };
        MutSlice$[u8]::copy_from(out_slice, in_slice);
        Reader::consume(r, *take_n);
        return Result$[usize, Error]::Ok{ *take_n };
    }
    if (*(r.fixed)) {
        return Result$[usize, Error]::Ok{ 0u };
    }
    let cap = *(r.cap);
    if (dst.length >= cap) {
        return reader_fill_once(r, dst);
    }
    set r.pos = 0u;
    set r.end = 0u;
    let ibuf = MutSlice$[u8]{ data = *(r.buf_ptr), length = cap };
    let res = reader_fill_once(r, ibuf);
    if (res is Result$[usize, Error]::Err) {
        return res;
    }
    let got = res as Result$[usize, Error]::Ok;
    if (got == 0u) {
        return Result$[usize, Error]::Ok{ 0u };
    }
    let take_n = @var(dst.length);
    if (*take_n > got) {
        set take_n = got;
    }
    let out_slice = MutSlice$[u8]::subslice(dst, 0u, *take_n);
    let in_slice = Slice$[u8]{ data = *(r.buf_ptr), length = *take_n };
    MutSlice$[u8]::copy_from(out_slice, in_slice);
    set r.pos = *take_n;
    set r.end = got;
    return Result$[usize, Error]::Ok{ *take_n };
}

@public
func Reader::read_exact(r: &Reader, dst: MutSlice$[u8]): Status$[Error] {
    let offset = @var(0u);
    while (*offset < dst.length) {
        let rem = MutSlice$[u8]::subslice(dst, *offset, dst.length - *offset);
        let res = Reader::read(r, rem);
        if (res is Result$[usize, Error]::Err) {
            return Status$[Error]::Err{ res as Result$[usize, Error]::Err };
        }
        let got = res as Result$[usize, Error]::Ok;
        if (got == 0u) {
            return Status$[Error]::Err{ Error::new(ErrorKind::UnexpectedEof) };
        }
        set offset = *offset + got;
    }
    return Status$[Error]::Ok;
}

@public
func copy(r: &Reader, w: &Writer): Result$[u64, Error] {
    let total = @var(0_u64);
    if (*(r.fixed) || *(r.cap) > 0u) {
        while (true) {
            let peek_res = Reader::peek(r);
            if (peek_res is Result$[Slice$[u8], Error]::Err) {
                return Result$[u64, Error]::Err{ peek_res as Result$[Slice$[u8], Error]::Err };
            }
            let chunk = peek_res as Result$[Slice$[u8], Error]::Ok;
            if (chunk.length == 0u) {
                return Result$[u64, Error]::Ok{ *total };
            }
            let wst = Writer::write(w, chunk);
            if (Status$[Error]::is_err(wst)) {
                return Result$[u64, Error]::Err{ Status$[Error]::unwrap_err(wst) };
            }
            Reader::consume(r, chunk.length);
            set total = *total + @itoi(u64, chunk.length);
        }
        return Result$[u64, Error]::Ok{ *total };
    }
    // Unbuffered Reader fallback using a small stack relay buffer
    let relay = @var_uninit([512u]u8);
    let relay_slice = MutSlice$[u8]::from_array$[512u](relay);
    while (true) {
        let rres = Reader::read(r, relay_slice);
        if (rres is Result$[usize, Error]::Err) {
            return Result$[u64, Error]::Err{ rres as Result$[usize, Error]::Err };
        }
        let got = rres as Result$[usize, Error]::Ok;
        if (got == 0u) {
            return Result$[u64, Error]::Ok{ *total };
        }
        let wst = Writer::write(w, Slice$[u8]{ data = relay[0u], length = got });
        if (Status$[Error]::is_err(wst)) {
            return Result$[u64, Error]::Err{ Status$[Error]::unwrap_err(wst) };
        }
        set total = *total + @itoi(u64, got);
    }
    return Result$[u64, Error]::Ok{ *total };
}
