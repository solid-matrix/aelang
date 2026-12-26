@public
variant Result$[T, E]: u8 {
    Ok: T,
    Err: E,
}

@public
func Result$[T, E]::is_ok(res: Result$[T, E]): bool {
    return res is Result$[T, E]::Ok;
}

@public
func Result$[T, E]::is_err(res: Result$[T, E]): bool {
    return res is Result$[T, E]::Err;
}

@public
func Result$[T, E]::unwrap(res: Result$[T, E]): T {
    return res as Result$[T, E]::Ok;
}

@public
func Result$[T, E]::unwrap_or(res: Result$[T, E], fallback: T): T {
    if (res is Result$[T, E]::Ok) {
        return res as Result$[T, E]::Ok;
    }
    return fallback;
}

@public
func Result$[T, E]::unwrap_err(res: Result$[T, E]): E {
    return res as Result$[T, E]::Err;
}

@public
func Result$[T, E]::format(w: &io::Writer, res: Result$[T, E], spec: String): Status$[Error]
    require T::format(&io::Writer, T, String): Status$[Error]
    require E::format(&io::Writer, E, String): Status$[Error]
{
    if (spec.length != 0u) {
        return Status$[Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    if (res is Result$[T, E]::Ok) {
        let st1 = io::Writer::write_string(w, "Ok(");
        if (Status$[Error]::is_err(st1)) { return st1; }
        let st2 = T::format(w, res as Result$[T, E]::Ok, "");
        if (Status$[Error]::is_err(st2)) { return st2; }
        return io::Writer::write_byte(w, 41_u8); // ')'
    }
    let st1 = io::Writer::write_string(w, "Err(");
    if (Status$[Error]::is_err(st1)) { return st1; }
    let st2 = E::format(w, res as Result$[T, E]::Err, "");
    if (Status$[Error]::is_err(st2)) { return st2; }
    return io::Writer::write_byte(w, 41_u8); // ')'
}
