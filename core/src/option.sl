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
