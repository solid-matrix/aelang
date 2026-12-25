// Unified zero-allocation error representation (ErrorDomain + code + ErrorKind).

@public
enum ErrorKind: u16 {
    Unknown = 0_u16,

    // General / I/O / Buffer / Formatting
    InvalidInput = 1_u16,
    InvalidFormat = 2_u16,
    InvalidEncoding = 3_u16,
    BufferTooSmall = 4_u16,
    UnexpectedEof = 5_u16,
    OutOfMemory = 6_u16,
    Unsupported = 7_u16,

    // OS / Resource / Concurrency / Network
    NotFound = 16_u16,
    PermissionDenied = 17_u16,
    AlreadyExists = 18_u16,
    InvalidHandle = 19_u16,
    NotADirectory = 20_u16,
    IsADirectory = 21_u16,
    DirectoryNotEmpty = 22_u16,
    BrokenPipe = 23_u16,
    Interrupted = 24_u16,
    WouldBlock = 25_u16,
    TimedOut = 26_u16,
    ConnectionReset = 27_u16,
    ConnectionRefused = 28_u16,
    AddrInUse = 29_u16,
}

@public
struct ErrorDomain {
    name: String,
    message: &func(u32): String,
}

@public
struct Error {
    domain: &readonly ErrorDomain,
    code: u32,
    kind: ErrorKind,
}

@internal
func core_error_message(code: u32): String {
    return "";
}

@public
let CORE_ERROR_DOMAIN: &readonly ErrorDomain = @const(ErrorDomain{
    name = "core",
    message = core_error_message,
});

@public
func Error::new(kind: ErrorKind): Error {
    return Error{
        domain = CORE_ERROR_DOMAIN,
        code = 0_u32,
        kind = kind,
    };
}

@public
func Error::from_domain(domain: &readonly ErrorDomain, code: u32, kind: ErrorKind): Error {
    return Error{
        domain = domain,
        code = code,
        kind = kind,
    };
}

@public
func Error::is_kind(err: Error, kind: ErrorKind): bool {
    return err.kind == kind;
}

@public
func Error::is_domain(err: Error, target: &readonly ErrorDomain): bool {
    if (err.domain == target) {
        return true;
    }
    if (err.domain == @null(&readonly ErrorDomain) || target == @null(&readonly ErrorDomain)) {
        return false;
    }
    return String::eq(*(err.domain.name), *(target.name));
}

@public
func Error::domain_name(err: Error): String {
    if (err.domain == @null(&readonly ErrorDomain)) {
        return "core";
    }
    return *(err.domain.name);
}

@public
func Error::kind_name(kind: ErrorKind): String {
    if (kind == ErrorKind::InvalidInput) { return "InvalidInput"; }
    if (kind == ErrorKind::InvalidFormat) { return "InvalidFormat"; }
    if (kind == ErrorKind::InvalidEncoding) { return "InvalidEncoding"; }
    if (kind == ErrorKind::BufferTooSmall) { return "BufferTooSmall"; }
    if (kind == ErrorKind::UnexpectedEof) { return "UnexpectedEof"; }
    if (kind == ErrorKind::OutOfMemory) { return "OutOfMemory"; }
    if (kind == ErrorKind::Unsupported) { return "Unsupported"; }
    if (kind == ErrorKind::NotFound) { return "NotFound"; }
    if (kind == ErrorKind::PermissionDenied) { return "PermissionDenied"; }
    if (kind == ErrorKind::AlreadyExists) { return "AlreadyExists"; }
    if (kind == ErrorKind::InvalidHandle) { return "InvalidHandle"; }
    if (kind == ErrorKind::NotADirectory) { return "NotADirectory"; }
    if (kind == ErrorKind::IsADirectory) { return "IsADirectory"; }
    if (kind == ErrorKind::DirectoryNotEmpty) { return "DirectoryNotEmpty"; }
    if (kind == ErrorKind::BrokenPipe) { return "BrokenPipe"; }
    if (kind == ErrorKind::Interrupted) { return "Interrupted"; }
    if (kind == ErrorKind::WouldBlock) { return "WouldBlock"; }
    if (kind == ErrorKind::TimedOut) { return "TimedOut"; }
    if (kind == ErrorKind::ConnectionReset) { return "ConnectionReset"; }
    if (kind == ErrorKind::ConnectionRefused) { return "ConnectionRefused"; }
    if (kind == ErrorKind::AddrInUse) { return "AddrInUse"; }
    return "Unknown";
}

@public
func Error::message(err: Error): String {
    if (err.domain != @null(&readonly ErrorDomain)) {
        let msg_fn: &func(u32): String = *(err.domain.message);
        if (msg_fn != @null(&func(u32): String)) {
            let msg: String = msg_fn(err.code);
            if (msg.length > 0u) {
                return msg;
            }
        }
    }
    return Error::kind_name(err.kind);
}

@internal
func write_u32_decimal(w: &io::Writer, val: u32): Status$[Error] {
    let digits: &[10u]u8 = @var_uninit([10u]u8);
    let n: &u32 = @var(val);
    let len: &usize = @var(0u);
    if (*n == 0_u32) {
        return io::Writer::write_byte(w, 48_u8);
    }
    while (*n > 0_u32) {
        let d: u32 = *n % 10_u32;
        set digits[*len] = @itoi(u8, 48_u32 + d);
        set len = *len + 1u;
        set n = *n / 10_u32;
    }
    let rev: &[10u]u8 = @var_uninit([10u]u8);
    let i: &usize = @var(0u);
    while (*i < *len) {
        set rev[*i] = *(digits[*len - 1u - *i]);
        set i = *i + 1u;
    }
    let slice: Slice$[u8] = Slice$[u8]{ data = rev[0u], length = *len };
    return io::Writer::write(w, slice);
}

@public
func Error::format(err: Error, w: &io::Writer, spec: String): Status$[Error] {
    if (spec.length != 0u) {
        return Status$[Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    let st1: Status$[Error] = io::Writer::write_str(w, Error::domain_name(err));
    if (Status$[Error]::is_err(st1)) { return st1; }
    if (err.code != 0_u32) {
        let st2: Status$[Error] = io::Writer::write_byte(w, 40_u8); // '('
        if (Status$[Error]::is_err(st2)) { return st2; }
        let st3: Status$[Error] = write_u32_decimal(w, err.code);
        if (Status$[Error]::is_err(st3)) { return st3; }
        let st4: Status$[Error] = io::Writer::write_byte(w, 41_u8); // ')'
        if (Status$[Error]::is_err(st4)) { return st4; }
    }
    let st5: Status$[Error] = io::Writer::write_str(w, ": ");
    if (Status$[Error]::is_err(st5)) { return st5; }
    return io::Writer::write_str(w, Error::message(err));
}
