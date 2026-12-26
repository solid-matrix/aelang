@public
variant Option$[T]: u8 {
    None,
    Some: T,
}

@public
func Option$[T]::is_some(opt: Option$[T]): bool {
    return opt is Option$[T]::Some;
}

@public
func Option$[T]::is_none(opt: Option$[T]): bool {
    return opt is Option$[T]::None;
}

@public
func Option$[T]::unwrap(opt: Option$[T]): T {
    return opt as Option$[T]::Some;
}

@public
func Option$[T]::unwrap_or(opt: Option$[T], fallback: T): T {
    if (opt is Option$[T]::Some) {
        return opt as Option$[T]::Some;
    }
    return fallback;
}

@public
func Option$[T]::format(w: &io::Writer, opt: Option$[T], spec: String): Status$[Error]
    require T::format(&io::Writer, T, String): Status$[Error]
{
    if (spec.length != 0u) {
        return Status$[Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    if (opt is Option$[T]::None) {
        return io::Writer::write_string(w, "None");
    }
    let st1 = io::Writer::write_string(w, "Some(");
    if (Status$[Error]::is_err(st1)) { return st1; }
    let st2 = T::format(w, opt as Option$[T]::Some, "");
    if (Status$[Error]::is_err(st2)) { return st2; }
    return io::Writer::write_byte(w, 41_u8); // ')'
}
