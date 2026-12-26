@public
@intrinsic
struct i16;

@public
let i16::MIN: i16 = -32768_i16;

@public
let i16::MAX: i16 = 32767_i16;

@public
func i16::zero(): i16 {
    return 0_i16;
}

@public
func i16::one(): i16 {
    return 1_i16;
}

@public
func i16::negate(value: i16): i16 {
    return -value;
}

@public
func i16::add(left: i16, right: i16): i16 {
    return left + right;
}

@public
func i16::sub(left: i16, right: i16): i16 {
    return left - right;
}

@public
func i16::mul(left: i16, right: i16): i16 {
    return left * right;
}

@public
func i16::div(left: i16, right: i16): i16 {
    return left / right;
}

@public
func i16::rem(left: i16, right: i16): i16 {
    return left % right;
}

@public
func i16::shift_left(left: i16, right: usize): i16 {
    return left << right;
}

@public
func i16::shift_right(left: i16, right: usize): i16 {
    return left >> right;
}

@public
func i16::equals(left: i16, right: i16): bool {
    return left == right;
}

@public
func i16::less_than(left: i16, right: i16): bool {
    return left < right;
}

@public
func i16::greater_than(left: i16, right: i16): bool {
    return left > right;
}

@public
func i16::less_or_equal(left: i16, right: i16): bool {
    return left <= right;
}

@public
func i16::greater_or_equal(left: i16, right: i16): bool {
    return left >= right;
}

@public
func i16::bit_or(left: i16, right: i16): i16 {
    return left | right;
}

@public
func i16::bit_and(left: i16, right: i16): i16 {
    return left & right;
}

@public
func i16::bit_xor(left: i16, right: i16): i16 {
    return left ^ right;
}

@public
func i16::bit_not(value: i16): i16 {
    return ~value;
}

@public
func i16::checked_add(left: i16, right: i16): Option$[i16] {
    if (right > 0_i16 && left > i16::MAX - right) {
        return Option$[i16]::None;
    }
    if (right < 0_i16 && left < i16::MIN - right) {
        return Option$[i16]::None;
    }
    return Option$[i16]::Some{ left + right };
}

@public
func i16::checked_sub(left: i16, right: i16): Option$[i16] {
    if (right < 0_i16 && left > i16::MAX + right) {
        return Option$[i16]::None;
    }
    if (right > 0_i16 && left < i16::MIN + right) {
        return Option$[i16]::None;
    }
    return Option$[i16]::Some{ left - right };
}

@public
func i16::checked_mul(left: i16, right: i16): Option$[i16] {
    if (left == 0_i16 || right == 0_i16) {
        return Option$[i16]::Some{ 0_i16 };
    }
    if ((left == i16::MIN && right == -1_i16) || (left == -1_i16 && right == i16::MIN)) {
        return Option$[i16]::None;
    }
    let prod = left * right;
    if (prod / left != right) {
        return Option$[i16]::None;
    }
    return Option$[i16]::Some{ prod };
}

@public
func i16::checked_div(left: i16, right: i16): Option$[i16] {
    if (right == 0_i16 || (left == i16::MIN && right == -1_i16)) {
        return Option$[i16]::None;
    }
    return Option$[i16]::Some{ left / right };
}

@public
func i16::checked_rem(left: i16, right: i16): Option$[i16] {
    if (right == 0_i16 || (left == i16::MIN && right == -1_i16)) {
        return Option$[i16]::None;
    }
    return Option$[i16]::Some{ left % right };
}

@public
func i16::saturating_add(left: i16, right: i16): i16 {
    if (right > 0_i16 && left > i16::MAX - right) {
        return i16::MAX;
    }
    if (right < 0_i16 && left < i16::MIN - right) {
        return i16::MIN;
    }
    return left + right;
}

@public
func i16::saturating_sub(left: i16, right: i16): i16 {
    if (right < 0_i16 && left > i16::MAX + right) {
        return i16::MAX;
    }
    if (right > 0_i16 && left < i16::MIN + right) {
        return i16::MIN;
    }
    return left - right;
}

@public
func i16::saturating_mul(left: i16, right: i16): i16 {
    let checked = i16::checked_mul(left, right);
    if (checked is Option$[i16]::Some) {
        return checked as Option$[i16]::Some;
    }
    if ((left < 0_i16) == (right < 0_i16)) {
        return i16::MAX;
    }
    return i16::MIN;
}

@public
func i16::format(w: &io::Writer, value: i16, spec: String): Status$[Error] {
    return fmt_i64_core(w, @itoi(i64, value), spec);
}

@public
func i16::parse(s: String, spec: String): Result$[i16, Error] {
    let res = parse_i64_bounded(s, spec, 32767_u64, 32768_u64);
    if (res is Result$[i64, Error]::Err) {
        return Result$[i16, Error]::Err{ res as Result$[i64, Error]::Err };
    }
    return Result$[i16, Error]::Ok{ @itoi(i16, res as Result$[i64, Error]::Ok) };
}

@public
func i16::from_random_bytes(bytes: Slice$[u8]): i16 {
    return @bitcast(i16, u16::from_random_bytes(bytes));
}

@public
@intrinsic
func i16::atomic_load_relaxed(ptr: &readonly i16): i16;

@public
@intrinsic
func i16::atomic_load_acquire(ptr: &readonly i16): i16;

@public
@intrinsic
func i16::atomic_load_seq_cst(ptr: &readonly i16): i16;

@public
@intrinsic
func i16::atomic_store_relaxed(ptr: &writeonly i16, value: i16);

@public
@intrinsic
func i16::atomic_store_release(ptr: &writeonly i16, value: i16);

@public
@intrinsic
func i16::atomic_store_seq_cst(ptr: &writeonly i16, value: i16);

@public
@intrinsic
func i16::atomic_swap_relaxed(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_swap_acquire(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_swap_release(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_swap_acq_rel(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_swap_seq_cst(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_add_relaxed(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_add_acquire(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_add_release(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_add_acq_rel(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_add_seq_cst(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_sub_relaxed(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_sub_acquire(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_sub_release(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_sub_acq_rel(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_sub_seq_cst(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_and_relaxed(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_and_acquire(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_and_release(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_and_acq_rel(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_and_seq_cst(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_or_relaxed(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_or_acquire(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_or_release(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_or_acq_rel(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_or_seq_cst(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_xor_relaxed(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_xor_acquire(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_xor_release(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_xor_acq_rel(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_fetch_xor_seq_cst(ptr: &i16, value: i16): i16;

@public
@intrinsic
func i16::atomic_cas_relaxed_relaxed(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_acquire_relaxed(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_acquire_acquire(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_release_relaxed(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_acq_rel_relaxed(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_acq_rel_acquire(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_seq_cst_relaxed(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_seq_cst_acquire(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_seq_cst_seq_cst(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_weak_relaxed_relaxed(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_weak_acquire_relaxed(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_weak_acquire_acquire(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_weak_release_relaxed(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_weak_acq_rel_relaxed(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_weak_acq_rel_acquire(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_weak_seq_cst_relaxed(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_weak_seq_cst_acquire(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];

@public
@intrinsic
func i16::atomic_cas_weak_seq_cst_seq_cst(ptr: &i16, expected: i16, desired: i16): Result$[i16, i16];
