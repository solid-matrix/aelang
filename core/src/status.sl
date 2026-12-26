@public
variant Status$[E]: u8 {
    Ok,
    Err: E,
}

@public
func Status$[E]::is_ok(st: Status$[E]): bool {
    return st is Status$[E]::Ok;
}

@public
func Status$[E]::is_err(st: Status$[E]): bool {
    return st is Status$[E]::Err;
}

@public
func Status$[E]::unwrap(st: Status$[E]) {
    if (st is Status$[E]::Err) {
        trap(@location("called Status::unwrap on Err"));
    }
}

@public
func Status$[E]::unwrap_err(st: Status$[E]): E {
    return st as Status$[E]::Err;
}

@public
func Status$[E]::format(w: &io::Writer, st: Status$[E], spec: String): Status$[Error]
    require E::format(&io::Writer, E, String): Status$[Error]
{
    if (spec.length != 0u) {
        return Status$[Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    if (st is Status$[E]::Ok) {
        return io::Writer::write_string(w, "Ok");
    }
    let st1 = io::Writer::write_string(w, "Err(");
    if (Status$[Error]::is_err(st1)) { return st1; }
    let st2 = E::format(w, st as Status$[E]::Err, "");
    if (Status$[Error]::is_err(st2)) { return st2; }
    return io::Writer::write_byte(w, 41_u8); // ')'
}
