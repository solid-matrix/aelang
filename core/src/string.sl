@public
struct String {
    data: &readonly u8,
    length: usize,
}

@public
func String::empty(): String {
    return "";
}

@public
func String::from_bytes(bytes: Slice$[u8]): String {
    return String{ data = bytes.data, length = bytes.length };
}

@public
func String::is_empty(s: String): bool {
    return s.length == 0u;
}

@public
func String::as_bytes(s: String): Slice$[u8] {
    return Slice$[u8]{ data = s.data, length = s.length };
}

@public
func String::byte_at(s: String, index: usize): u8 {
    if (index >= s.length) {
        trap(@location("string index out of bounds"));
    }
    return *@offset(s.data, @itoi(isize, index));
}

@public
func String::subslice(s: String, start: usize, count: usize): String {
    if (start > s.length || count > s.length - start) {
        trap(@location("string subslice out of bounds"));
    }
    if (count == 0u) {
        return "";
    }
    return String{
        data = @offset(s.data, @itoi(isize, start)),
        length = count,
    };
}

@public
func String::equals(left: String, right: String): bool {
    if (left.length != right.length) {
        return false;
    }
    let idx = @var(0u);
    while (*idx < left.length) {
        let offset = @itoi(isize, *idx);
        let a = *@offset(left.data, offset);
        let b = *@offset(right.data, offset);
        if (a != b) {
            return false;
        }
        set idx = *idx + 1u;
    }
    return true;
}

@public
func String::starts_with(s: String, prefix: String): bool {
    if (prefix.length > s.length) {
        return false;
    }
    return String::equals(String::subslice(s, 0u, prefix.length), prefix);
}

@public
func String::ends_with(s: String, suffix: String): bool {
    if (suffix.length > s.length) {
        return false;
    }
    return String::equals(String::subslice(s, s.length - suffix.length, suffix.length), suffix);
}

@public
func String::format(w: &io::Writer, s: String, spec: String): Status$[Error] {
    if (spec.length != 0u) {
        return Status$[Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    return io::Writer::write_string(w, s);
}
