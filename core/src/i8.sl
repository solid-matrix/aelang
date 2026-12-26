@public
@intrinsic
struct i8;

@public
let i8::MIN: i8 = -128_i8;

@public
let i8::MAX: i8 = 127_i8;

@public
func i8::zero(): i8 {
    return 0_i8;
}

@public
func i8::one(): i8 {
    return 1_i8;
}

@public
func i8::negate(value: i8): i8 {
    return -value;
}

@public
func i8::add(left: i8, right: i8): i8 {
    return left + right;
}

@public
func i8::sub(left: i8, right: i8): i8 {
    return left - right;
}

@public
func i8::mul(left: i8, right: i8): i8 {
    return left * right;
}

@public
func i8::div(left: i8, right: i8): i8 {
    return left / right;
}

@public
func i8::rem(left: i8, right: i8): i8 {
    return left % right;
}

@public
func i8::shift_left(left: i8, right: usize): i8 {
    return left << right;
}

@public
func i8::shift_right(left: i8, right: usize): i8 {
    return left >> right;
}

@public
func i8::equals(left: i8, right: i8): bool {
    return left == right;
}

@public
func i8::less_than(left: i8, right: i8): bool {
    return left < right;
}

@public
func i8::greater_than(left: i8, right: i8): bool {
    return left > right;
}

@public
func i8::less_or_equal(left: i8, right: i8): bool {
    return left <= right;
}

@public
func i8::greater_or_equal(left: i8, right: i8): bool {
    return left >= right;
}

@public
func i8::bit_or(left: i8, right: i8): i8 {
    return left | right;
}

@public
func i8::bit_and(left: i8, right: i8): i8 {
    return left & right;
}

@public
func i8::bit_xor(left: i8, right: i8): i8 {
    return left ^ right;
}

@public
func i8::bit_not(value: i8): i8 {
    return ~value;
}

@public
func i8::checked_add(left: i8, right: i8): Option$[i8] {
    if (right > 0_i8 && left > i8::MAX - right) {
        return Option$[i8]::None;
    }
    if (right < 0_i8 && left < i8::MIN - right) {
        return Option$[i8]::None;
    }
    return Option$[i8]::Some{ left + right };
}

@public
func i8::checked_sub(left: i8, right: i8): Option$[i8] {
    if (right < 0_i8 && left > i8::MAX + right) {
        return Option$[i8]::None;
    }
    if (right > 0_i8 && left < i8::MIN + right) {
        return Option$[i8]::None;
    }
    return Option$[i8]::Some{ left - right };
}

@public
func i8::checked_mul(left: i8, right: i8): Option$[i8] {
    if (left == 0_i8 || right == 0_i8) {
        return Option$[i8]::Some{ 0_i8 };
    }
    if ((left == i8::MIN && right == -1_i8) || (left == -1_i8 && right == i8::MIN)) {
        return Option$[i8]::None;
    }
    let prod = left * right;
    if (prod / left != right) {
        return Option$[i8]::None;
    }
    return Option$[i8]::Some{ prod };
}

@public
func i8::checked_div(left: i8, right: i8): Option$[i8] {
    if (right == 0_i8 || (left == i8::MIN && right == -1_i8)) {
        return Option$[i8]::None;
    }
    return Option$[i8]::Some{ left / right };
}

@public
func i8::checked_rem(left: i8, right: i8): Option$[i8] {
    if (right == 0_i8 || (left == i8::MIN && right == -1_i8)) {
        return Option$[i8]::None;
    }
    return Option$[i8]::Some{ left % right };
}

@public
func i8::saturating_add(left: i8, right: i8): i8 {
    if (right > 0_i8 && left > i8::MAX - right) {
        return i8::MAX;
    }
    if (right < 0_i8 && left < i8::MIN - right) {
        return i8::MIN;
    }
    return left + right;
}

@public
func i8::saturating_sub(left: i8, right: i8): i8 {
    if (right < 0_i8 && left > i8::MAX + right) {
        return i8::MAX;
    }
    if (right > 0_i8 && left < i8::MIN + right) {
        return i8::MIN;
    }
    return left - right;
}

@public
func i8::saturating_mul(left: i8, right: i8): i8 {
    let checked = i8::checked_mul(left, right);
    if (checked is Option$[i8]::Some) {
        return checked as Option$[i8]::Some;
    }
    if ((left < 0_i8) == (right < 0_i8)) {
        return i8::MAX;
    }
    return i8::MIN;
}

@public
func i8::format(w: &io::Writer, value: i8, spec: String): Status$[Error] {
    return fmt_i64_core(w, @itoi(i64, value), spec);
}

@public
func i8::parse(s: String, spec: String): Result$[i8, Error] {
    let res = parse_i64_bounded(s, spec, 127_u64, 128_u64);
    if (res is Result$[i64, Error]::Err) {
        return Result$[i8, Error]::Err{ res as Result$[i64, Error]::Err };
    }
    return Result$[i8, Error]::Ok{ @itoi(i8, res as Result$[i64, Error]::Ok) };
}

@public
func i8::from_random_bytes(bytes: Slice$[u8]): i8 {
    return @bitcast(i8, u8::from_random_bytes(bytes));
}

@public
@intrinsic
func i8::atomic_load_relaxed(ptr: &readonly i8): i8;

@public
@intrinsic
func i8::atomic_load_acquire(ptr: &readonly i8): i8;

@public
@intrinsic
func i8::atomic_load_seq_cst(ptr: &readonly i8): i8;

@public
@intrinsic
func i8::atomic_store_relaxed(ptr: &writeonly i8, value: i8);

@public
@intrinsic
func i8::atomic_store_release(ptr: &writeonly i8, value: i8);

@public
@intrinsic
func i8::atomic_store_seq_cst(ptr: &writeonly i8, value: i8);

@public
@intrinsic
func i8::atomic_swap_relaxed(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_swap_acquire(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_swap_release(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_swap_acq_rel(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_swap_seq_cst(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_add_relaxed(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_add_acquire(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_add_release(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_add_acq_rel(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_add_seq_cst(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_sub_relaxed(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_sub_acquire(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_sub_release(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_sub_acq_rel(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_sub_seq_cst(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_and_relaxed(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_and_acquire(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_and_release(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_and_acq_rel(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_and_seq_cst(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_or_relaxed(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_or_acquire(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_or_release(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_or_acq_rel(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_or_seq_cst(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_xor_relaxed(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_xor_acquire(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_xor_release(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_xor_acq_rel(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_fetch_xor_seq_cst(ptr: &i8, value: i8): i8;

@public
@intrinsic
func i8::atomic_cas_relaxed_relaxed(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_acquire_relaxed(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_acquire_acquire(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_release_relaxed(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_acq_rel_relaxed(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_acq_rel_acquire(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_seq_cst_relaxed(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_seq_cst_acquire(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_seq_cst_seq_cst(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_weak_relaxed_relaxed(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_weak_acquire_relaxed(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_weak_acquire_acquire(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_weak_release_relaxed(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_weak_acq_rel_relaxed(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_weak_acq_rel_acquire(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_weak_seq_cst_relaxed(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_weak_seq_cst_acquire(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];

@public
@intrinsic
func i8::atomic_cas_weak_seq_cst_seq_cst(ptr: &i8, expected: i8, desired: i8): Result$[i8, i8];
