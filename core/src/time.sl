// OS-independent UTC wall-clock timestamp anchored at Unix Epoch (1970-01-01T00:00:00Z).
// Representation: exact instant = secs_val + nanos_val * 1e-9, with 0 <= nanos_val < 1_000_000_000.

@public
struct Time {
    @internal secs_val: i64,
    @internal nanos_val: u32,
}

@public
let Time::UNIX_EPOCH: Time = Time{
    secs_val = 0_i64,
    nanos_val = 0_u32,
};

@public
func Time::from_unix(seconds: i64, nanoseconds: u32): Time {
    let extra = @itoi(i64, nanoseconds / DURATION_NANOS_PER_SEC_U32);
    let rem = nanoseconds % DURATION_NANOS_PER_SEC_U32;
    let sum = i64::checked_add(seconds, extra);
    if (sum is Option$[i64]::None) {
        return Time{ secs_val = i64::MAX, nanos_val = 999_999_999_u32 };
    }
    return Time{ secs_val = sum as Option$[i64]::Some, nanos_val = rem };
}

@public
func Time::unix_seconds(t: Time): i64 {
    return t.secs_val;
}

@public
func Time::subsecond_nanoseconds(t: Time): u32 {
    return t.nanos_val;
}

@public
func Time::equals(a: Time, b: Time): bool {
    return a.secs_val == b.secs_val && a.nanos_val == b.nanos_val;
}

@public
func Time::less_than(a: Time, b: Time): bool {
    if (a.secs_val != b.secs_val) {
        return a.secs_val < b.secs_val;
    }
    return a.nanos_val < b.nanos_val;
}

@public
func Time::less_or_equal(a: Time, b: Time): bool {
    return !Time::less_than(b, a);
}

@public
func Time::greater_than(a: Time, b: Time): bool {
    return Time::less_than(b, a);
}

@public
func Time::greater_or_equal(a: Time, b: Time): bool {
    return !Time::less_than(a, b);
}

@public
func Time::duration_since(later: Time, earlier: Time): Option$[Duration] {
    if (Time::less_than(later, earlier)) {
        return Option$[Duration]::None;
    }
    // Two's complement unsigned subtraction is exact across the full i64::MIN..i64::MAX span.
    let diff_secs = @itoi(u64, later.secs_val) - @itoi(u64, earlier.secs_val);
    if (later.nanos_val >= earlier.nanos_val) {
        return Option$[Duration]::Some{
            Duration{
                secs_val = diff_secs,
                nanos_val = later.nanos_val - earlier.nanos_val,
            }
        };
    }
    return Option$[Duration]::Some{
        Duration{
            secs_val = diff_secs - 1_u64,
            nanos_val = later.nanos_val + DURATION_NANOS_PER_SEC_U32 - earlier.nanos_val,
        }
    };
}

@public
func Time::checked_add(t: Time, d: Duration): Option$[Time] {
    let n = @var(t.nanos_val + d.nanos_val);
    let carry = @var(0_u64);
    if (*n >= DURATION_NANOS_PER_SEC_U32) {
        set n = *n - DURATION_NANOS_PER_SEC_U32;
        set carry = 1_u64;
    }
    let add_opt = u64::checked_add(d.secs_val, *carry);
    if (add_opt is Option$[u64]::None) {
        return Option$[Time]::None;
    }
    let add_s = add_opt as Option$[u64]::Some;
    let max_add = @itoi(u64, i64::MAX) - @itoi(u64, t.secs_val);
    if (add_s > max_add) {
        return Option$[Time]::None;
    }
    let next_secs = @itoi(i64, @itoi(u64, t.secs_val) + add_s);
    return Option$[Time]::Some{ Time{ secs_val = next_secs, nanos_val = *n } };
}

@public
func Time::checked_sub(t: Time, d: Duration): Option$[Time] {
    let n = @var(0_u32);
    let borrow = @var(0_u64);
    if (t.nanos_val >= d.nanos_val) {
        set n = t.nanos_val - d.nanos_val;
    } else {
        set n = t.nanos_val + DURATION_NANOS_PER_SEC_U32 - d.nanos_val;
        set borrow = 1_u64;
    }
    let sub_opt = u64::checked_add(d.secs_val, *borrow);
    if (sub_opt is Option$[u64]::None) {
        return Option$[Time]::None;
    }
    let sub_s = sub_opt as Option$[u64]::Some;
    let max_sub = @itoi(u64, t.secs_val) - @itoi(u64, i64::MIN);
    if (sub_s > max_sub) {
        return Option$[Time]::None;
    }
    let next_secs = @itoi(i64, @itoi(u64, t.secs_val) - sub_s);
    return Option$[Time]::Some{ Time{ secs_val = next_secs, nanos_val = *n } };
}
