// OS-independent monotonic clock reading (opaque origin; only relative arithmetic & comparison).

@public
struct Instant {
    @internal secs_val: u64,
    @internal nanos_val: u32,
}

@public
func Instant::from_raw(seconds: u64, nanoseconds: u32): Instant {
    let extra = @itoi(u64, nanoseconds / DURATION_NANOS_PER_SEC_U32);
    let rem = nanoseconds % DURATION_NANOS_PER_SEC_U32;
    let sum = u64::checked_add(seconds, extra);
    if (sum is Option$[u64]::None) {
        return Instant{ secs_val = u64::MAX, nanos_val = 999_999_999_u32 };
    }
    return Instant{ secs_val = sum as Option$[u64]::Some, nanos_val = rem };
}

@public
func Instant::equals(a: Instant, b: Instant): bool {
    return a.secs_val == b.secs_val && a.nanos_val == b.nanos_val;
}

@public
func Instant::less_than(a: Instant, b: Instant): bool {
    if (a.secs_val != b.secs_val) {
        return a.secs_val < b.secs_val;
    }
    return a.nanos_val < b.nanos_val;
}

@public
func Instant::less_or_equal(a: Instant, b: Instant): bool {
    return !Instant::less_than(b, a);
}

@public
func Instant::greater_than(a: Instant, b: Instant): bool {
    return Instant::less_than(b, a);
}

@public
func Instant::greater_or_equal(a: Instant, b: Instant): bool {
    return !Instant::less_than(a, b);
}

@public
func Instant::checked_duration_since(later: Instant, earlier: Instant): Option$[Duration] {
    if (Instant::less_than(later, earlier)) {
        return Option$[Duration]::None;
    }
    if (later.nanos_val >= earlier.nanos_val) {
        return Option$[Duration]::Some{
            Duration{
                secs_val = later.secs_val - earlier.secs_val,
                nanos_val = later.nanos_val - earlier.nanos_val,
            }
        };
    }
    return Option$[Duration]::Some{
        Duration{
            secs_val = later.secs_val - earlier.secs_val - 1_u64,
            nanos_val = later.nanos_val + DURATION_NANOS_PER_SEC_U32 - earlier.nanos_val,
        }
    };
}

@public
func Instant::duration_since(later: Instant, earlier: Instant): Duration {
    let opt = Instant::checked_duration_since(later, earlier);
    if (opt is Option$[Duration]::None) {
        return Duration::ZERO;
    }
    return opt as Option$[Duration]::Some;
}

@public
func Instant::checked_add(t: Instant, d: Duration): Option$[Instant] {
    let s_opt = u64::checked_add(t.secs_val, d.secs_val);
    if (s_opt is Option$[u64]::None) {
        return Option$[Instant]::None;
    }
    let s = @var(s_opt as Option$[u64]::Some);
    let n = @var(t.nanos_val + d.nanos_val);
    if (*n >= DURATION_NANOS_PER_SEC_U32) {
        let carry_opt = u64::checked_add(*s, 1_u64);
        if (carry_opt is Option$[u64]::None) {
            return Option$[Instant]::None;
        }
        set s = carry_opt as Option$[u64]::Some;
        set n = *n - DURATION_NANOS_PER_SEC_U32;
    }
    return Option$[Instant]::Some{ Instant{ secs_val = *s, nanos_val = *n } };
}

@public
func Instant::checked_sub(t: Instant, d: Duration): Option$[Instant] {
    if (t.secs_val < d.secs_val || (t.secs_val == d.secs_val && t.nanos_val < d.nanos_val)) {
        return Option$[Instant]::None;
    }
    if (t.nanos_val >= d.nanos_val) {
        return Option$[Instant]::Some{
            Instant{
                secs_val = t.secs_val - d.secs_val,
                nanos_val = t.nanos_val - d.nanos_val,
            }
        };
    }
    return Option$[Instant]::Some{
        Instant{
            secs_val = t.secs_val - d.secs_val - 1_u64,
            nanos_val = t.nanos_val + DURATION_NANOS_PER_SEC_U32 - d.nanos_val,
        }
    };
}
