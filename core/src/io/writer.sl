// OS-independent unified buffered output interface (io::Writer).

@public
struct Writer {
    @internal buffer: MutSlice$[u8],
    @internal pos: usize,
    @internal ctx: usize,
    @internal drain_fn: &func(&Writer, Slice$[u8]): Status$[Error],
}

@internal
func slice_drain(w: &Writer, data: Slice$[u8]): Status$[Error] {
    if (data.length == 0u) {
        return Status$[Error]::Ok;
    }
    return Status$[Error]::Err{ Error::new(ErrorKind::BufferTooSmall) };
}

@internal
func discard_drain(w: &Writer, data: Slice$[u8]): Status$[Error] {
    set w.pos = 0u;
    return Status$[Error]::Ok;
}

@internal
func write_all_ref$[S](sink: &S, data: Slice$[u8]): Status$[Error]
    require S::write(&S, Slice$[u8]): Result$[usize, Error]
{
    let offset: &usize = @var(0u);
    while (*offset < data.length) {
        let rem: Slice$[u8] = Slice$[u8]::subslice(data, *offset, data.length - *offset);
        let res: Result$[usize, Error] = S::write(sink, rem);
        if (res is Result$[usize, Error]::Err) {
            let err: Error = res as Result$[usize, Error]::Err;
            if (err.kind == ErrorKind::Interrupted) {
                continue;
            }
            return Status$[Error]::Err{ err };
        }
        let n: usize = res as Result$[usize, Error]::Ok;
        if (n == 0u) {
            return Status$[Error]::Err{ Error::new(ErrorKind::Unknown) };
        }
        set offset = *offset + n;
    }
    return Status$[Error]::Ok;
}

@internal
func ref_drain$[S](w: &Writer, data: Slice$[u8]): Status$[Error]
    require S::write(&S, Slice$[u8]): Result$[usize, Error]
{
    let sink: &S = @bitcast(&S, *(w.ctx));
    while (*(w.pos) > 0u) {
        let pending: Slice$[u8] = Writer::buffered(w);
        let res: Result$[usize, Error] = S::write(sink, pending);
        if (res is Result$[usize, Error]::Err) {
            let err: Error = res as Result$[usize, Error]::Err;
            if (err.kind == ErrorKind::Interrupted) {
                continue;
            }
            return Status$[Error]::Err{ err };
        }
        let n: usize = res as Result$[usize, Error]::Ok;
        if (n == 0u) {
            return Status$[Error]::Err{ Error::new(ErrorKind::Unknown) };
        }
        Writer::consume(w, n);
    }
    if (data.length == 0u) {
        return Status$[Error]::Ok;
    }
    let cap: usize = (*(w.buffer)).length;
    if (data.length >= cap) {
        return write_all_ref$[S](sink, data);
    }
    return Writer::write(w, data);
}

@public
func Writer::from_raw(
    buffer: MutSlice$[u8],
    ctx: usize,
    drain_fn: &func(&Writer, Slice$[u8]): Status$[Error]
): Writer {
    if (drain_fn == @null(&func(&Writer, Slice$[u8]): Status$[Error])) {
        trap(@location("io::Writer::from_raw requires non-null drain_fn"));
    }
    return Writer{
        buffer = buffer,
        pos = 0u,
        ctx = ctx,
        drain_fn = drain_fn,
    };
}

@public
func Writer::from_slice(buffer: MutSlice$[u8]): Writer {
    return Writer{
        buffer = buffer,
        pos = 0u,
        ctx = 0u,
        drain_fn = slice_drain,
    };
}

@public
func Writer::discard(): Writer {
    return Writer{
        buffer = MutSlice$[u8]::empty(),
        pos = 0u,
        ctx = 0u,
        drain_fn = discard_drain,
    };
}

@public
func Writer::from_ref$[S](sink: &S, buffer: MutSlice$[u8]): Writer
    require S::write(&S, Slice$[u8]): Result$[usize, Error]
{
    return Writer{
        buffer = buffer,
        pos = 0u,
        ctx = @bitcast(usize, sink),
        drain_fn = ref_drain$[S],
    };
}

@public
func Writer::context(w: &readonly Writer): usize {
    return *(w.ctx);
}

@public
func Writer::capacity(w: &readonly Writer): usize {
    return (*(w.buffer)).length;
}

@public
func Writer::remaining(w: &readonly Writer): usize {
    return (*(w.buffer)).length - *(w.pos);
}

@public
func Writer::buffered(w: &readonly Writer): Slice$[u8] {
    let cur_pos: usize = *(w.pos);
    if (cur_pos == 0u) {
        return Slice$[u8]::empty();
    }
    let buf: MutSlice$[u8] = *(w.buffer);
    return Slice$[u8]{ data = buf.data, length = cur_pos };
}

@public
func Writer::buffered_str(w: &readonly Writer): String {
    let cur_pos: usize = *(w.pos);
    if (cur_pos == 0u) {
        return String::empty();
    }
    let buf: MutSlice$[u8] = *(w.buffer);
    return String{ data = buf.data, length = cur_pos };
}

@public
func Writer::clear(w: &Writer) {
    set w.pos = 0u;
}

@public
func Writer::consume(w: &Writer, count: usize) {
    let cur_pos: usize = *(w.pos);
    if (count == 0u) {
        return;
    }
    if (count >= cur_pos) {
        set w.pos = 0u;
        return;
    }
    let rem: usize = cur_pos - count;
    let buf: MutSlice$[u8] = *(w.buffer);
    let dst: MutSlice$[u8] = MutSlice$[u8]::subslice(buf, 0u, rem);
    let src: Slice$[u8] = Slice$[u8]{
        data = @offset(buf.data, @itoi(isize, count)),
        length = rem,
    };
    MutSlice$[u8]::copy_from(dst, src);
    set w.pos = rem;
}

@public
func Writer::write(w: &Writer, data: Slice$[u8]): Status$[Error] {
    if (data.length == 0u) {
        return Status$[Error]::Ok;
    }
    let buf: MutSlice$[u8] = *(w.buffer);
    let cur_pos: usize = *(w.pos);
    let avail: usize = buf.length - cur_pos;
    if (data.length <= avail) {
        let dst: MutSlice$[u8] = MutSlice$[u8]::subslice(buf, cur_pos, data.length);
        MutSlice$[u8]::copy_from(dst, data);
        set w.pos = cur_pos + data.length;
        return Status$[Error]::Ok;
    }
    return (*(w.drain_fn))(w, data);
}

@public
func Writer::write_byte(w: &Writer, byte: u8): Status$[Error] {
    let buf: MutSlice$[u8] = *(w.buffer);
    let cur_pos: usize = *(w.pos);
    if (cur_pos < buf.length) {
        set @offset(buf.data, @itoi(isize, cur_pos)) = byte;
        set w.pos = cur_pos + 1u;
        return Status$[Error]::Ok;
    }
    let one: &[1u]u8 = @var([1u]u8{ byte });
    return (*(w.drain_fn))(w, Slice$[u8]::from_array$[1u](one));
}

@public
func Writer::write_str(w: &Writer, s: String): Status$[Error] {
    return Writer::write(w, String::as_bytes(s));
}

@public
func Writer::flush(w: &Writer): Status$[Error] {
    if (*(w.pos) == 0u) {
        return Status$[Error]::Ok;
    }
    return (*(w.drain_fn))(w, Slice$[u8]::empty());
}

@public
func Writer::format$[V](w: &Writer, value: V, spec: String): Status$[Error]
    require V::format(V, &Writer, String): Status$[Error]
{
    return V::format(value, w, spec);
}
