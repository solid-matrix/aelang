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
