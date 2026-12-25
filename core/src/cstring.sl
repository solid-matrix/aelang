@public
struct CString {
    data: &readonly u8,
}

@public
func CString::from_raw(ptr: &readonly u8): CString {
    return CString{ data = ptr };
}

@public
func CString::as_ptr(s: CString): &readonly u8 {
    return s.data;
}

@public
func CString::is_null(s: CString): bool {
    return s.data == @null(&readonly u8);
}

@public
func CString::length(s: CString): usize {
    if (s.data == @null(&readonly u8)) {
        return 0u;
    }
    let len: &usize = @var(0u);
    while (*@offset(s.data, @itoi(isize, *len)) != 0u8) {
        set len = *len + 1u;
    }
    return *len;
}

@public
func CString::as_bytes(s: CString): Slice$[u8] {
    let n: usize = CString::length(s);
    if (n == 0u) {
        return Slice$[u8]::empty();
    }
    return Slice$[u8]{ data = s.data, length = n };
}

@public
func CString::as_string(s: CString): String {
    let n: usize = CString::length(s);
    if (n == 0u) {
        return String::empty();
    }
    return String{ data = s.data, length = n };
}
