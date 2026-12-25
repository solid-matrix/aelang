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
