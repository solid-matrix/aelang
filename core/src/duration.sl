// OS-independent non-negative time span (nanosecond precision, up to ~584 billion years).

@internal let DURATION_NANOS_PER_SEC_U32: u32 = 1_000_000_000_u32;
@internal let DURATION_NANOS_PER_SEC_U64: u64 = 1_000_000_000_u64;

@public
struct Duration {
    @internal secs_val: u64,
    @internal nanos_val: u32,
}

@public
let Duration::ZERO: Duration = Duration{
    secs_val = 0_u64,
    nanos_val = 0_u32,
};

@public
func Duration::new(seconds: u64, nanoseconds: u32): Duration {
    let extra = @itoi(u64, nanoseconds / DURATION_NANOS_PER_SEC_U32);
    let rem = nanoseconds % DURATION_NANOS_PER_SEC_U32;
    let sum = u64::checked_add(seconds, extra);
    if (sum is Option$[u64]::None) {
        return Duration{ secs_val = u64::MAX, nanos_val = 999_999_999_u32 };
    }
    return Duration{ secs_val = sum as Option$[u64]::Some, nanos_val = rem };
}

@public
func Duration::from_seconds(seconds: u64): Duration {
    return Duration{ secs_val = seconds, nanos_val = 0_u32 };
}

@public
func Duration::from_milliseconds(milliseconds: u64): Duration {
    return Duration{
        secs_val = milliseconds / 1_000_u64,
        nanos_val = @itoi(u32, (milliseconds % 1_000_u64) * 1_000_000_u64),
    };
}

@public
func Duration::from_microseconds(microseconds: u64): Duration {
    return Duration{
        secs_val = microseconds / 1_000_000_u64,
        nanos_val = @itoi(u32, (microseconds % 1_000_000_u64) * 1_000_u64),
    };
}

@public
func Duration::from_nanoseconds(nanoseconds: u64): Duration {
    return Duration{
        secs_val = nanoseconds / DURATION_NANOS_PER_SEC_U64,
        nanos_val = @itoi(u32, nanoseconds % DURATION_NANOS_PER_SEC_U64),
    };
}

@public
func Duration::is_zero(d: Duration): bool {
    return d.secs_val == 0_u64 && d.nanos_val == 0_u32;
}

@public
func Duration::seconds(d: Duration): u64 {
    return d.secs_val;
}

@public
func Duration::subsecond_nanoseconds(d: Duration): u32 {
    return d.nanos_val;
}

@public
func Duration::as_milliseconds(d: Duration): u64 {
    return u64::saturating_add(
        u64::saturating_mul(d.secs_val, 1_000_u64),
        @itoi(u64, d.nanos_val / 1_000_000_u32)
    );
}

@public
func Duration::as_microseconds(d: Duration): u64 {
    return u64::saturating_add(
        u64::saturating_mul(d.secs_val, 1_000_000_u64),
        @itoi(u64, d.nanos_val / 1_000_u32)
    );
}

@public
func Duration::as_nanoseconds(d: Duration): u64 {
    return u64::saturating_add(
        u64::saturating_mul(d.secs_val, DURATION_NANOS_PER_SEC_U64),
        @itoi(u64, d.nanos_val)
    );
}

@public
func Duration::as_seconds_f64(d: Duration): f64 {
    return @itof(f64, d.secs_val) + @itof(f64, d.nanos_val) / 1.0e9_f64;
}

@public
func Duration::equals(a: Duration, b: Duration): bool {
    return a.secs_val == b.secs_val && a.nanos_val == b.nanos_val;
}

@public
func Duration::less_than(a: Duration, b: Duration): bool {
    if (a.secs_val != b.secs_val) {
        return a.secs_val < b.secs_val;
    }
    return a.nanos_val < b.nanos_val;
}

@public
func Duration::less_or_equal(a: Duration, b: Duration): bool {
    return !Duration::less_than(b, a);
}

@public
func Duration::greater_than(a: Duration, b: Duration): bool {
    return Duration::less_than(b, a);
}

@public
func Duration::greater_or_equal(a: Duration, b: Duration): bool {
    return !Duration::less_than(a, b);
}

@public
func Duration::checked_add(a: Duration, b: Duration): Option$[Duration] {
    let s_opt = u64::checked_add(a.secs_val, b.secs_val);
    if (s_opt is Option$[u64]::None) {
        return Option$[Duration]::None;
    }
    let s = @var(s_opt as Option$[u64]::Some);
    let n = @var(a.nanos_val + b.nanos_val);
    if (*n >= DURATION_NANOS_PER_SEC_U32) {
        let carry_opt = u64::checked_add(*s, 1_u64);
        if (carry_opt is Option$[u64]::None) {
            return Option$[Duration]::None;
        }
        set s = carry_opt as Option$[u64]::Some;
        set n = *n - DURATION_NANOS_PER_SEC_U32;
    }
    return Option$[Duration]::Some{ Duration{ secs_val = *s, nanos_val = *n } };
}

@public
func Duration::checked_sub(a: Duration, b: Duration): Option$[Duration] {
    if (Duration::less_than(a, b)) {
        return Option$[Duration]::None;
    }
    if (a.nanos_val >= b.nanos_val) {
        return Option$[Duration]::Some{
            Duration{
                secs_val = a.secs_val - b.secs_val,
                nanos_val = a.nanos_val - b.nanos_val,
            }
        };
    }
    return Option$[Duration]::Some{
        Duration{
            secs_val = a.secs_val - b.secs_val - 1_u64,
            nanos_val = a.nanos_val + DURATION_NANOS_PER_SEC_U32 - b.nanos_val,
        }
    };
}

@public
func Duration::saturating_add(a: Duration, b: Duration): Duration {
    let opt = Duration::checked_add(a, b);
    if (opt is Option$[Duration]::None) {
        return Duration{ secs_val = u64::MAX, nanos_val = 999_999_999_u32 };
    }
    return opt as Option$[Duration]::Some;
}

@public
func Duration::saturating_sub(a: Duration, b: Duration): Duration {
    let opt = Duration::checked_sub(a, b);
    if (opt is Option$[Duration]::None) {
        return Duration::ZERO;
    }
    return opt as Option$[Duration]::Some;
}

@internal
func fmt_duration_scaled(w: &io::Writer, whole: u64, frac: u32, width: usize, unit: String): Status$[Error] {
    let st_w = fmt_u64_core(w, false, whole, "");
    if (Status$[Error]::is_err(st_w)) { return st_w; }
    if (frac > 0_u32) {
        let st_dot = io::Writer::write_byte(w, 46_u8); // '.'
        if (Status$[Error]::is_err(st_dot)) { return st_dot; }
        let digits = @var_uninit([9u]u8);
        let tmp = @var(frac);
        let k = @var(width);
        while (*k > 0u) {
            set k = *k - 1u;
            set digits[*k] = @itoi(u8, 48_u32 + (*tmp % 10_u32));
            set tmp = *tmp / 10_u32;
        }
        let dlen = @var(width);
        while (*dlen > 0u && *(digits[*dlen - 1u]) == 48_u8) {
            set dlen = *dlen - 1u;
        }
        let st_f = io::Writer::write(w, Slice$[u8]{ data = digits[0u], length = *dlen });
        if (Status$[Error]::is_err(st_f)) { return st_f; }
    }
    return io::Writer::write_string(w, unit);
}

@public
func Duration::format(w: &io::Writer, d: Duration, spec: String): Status$[Error] {
    if (spec.length != 0u) {
        return Status$[Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    if (d.secs_val == 0_u64 && d.nanos_val == 0_u32) {
        return io::Writer::write_string(w, "0s");
    }
    if (d.secs_val > 0_u64) {
        return fmt_duration_scaled(w, d.secs_val, d.nanos_val, 9u, "s");
    }
    if (d.nanos_val >= 1_000_000_u32) {
        return fmt_duration_scaled(
            w,
            @itoi(u64, d.nanos_val / 1_000_000_u32),
            d.nanos_val % 1_000_000_u32,
            6u,
            "ms"
        );
    }
    if (d.nanos_val >= 1_000_u32) {
        return fmt_duration_scaled(
            w,
            @itoi(u64, d.nanos_val / 1_000_u32),
            d.nanos_val % 1_000_u32,
            3u,
            "us"
        );
    }
    let st_ns = fmt_u64_core(w, false, @itoi(u64, d.nanos_val), "");
    if (Status$[Error]::is_err(st_ns)) { return st_ns; }
    return io::Writer::write_string(w, "ns");
}
