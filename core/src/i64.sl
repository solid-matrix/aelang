@public
@intrinsic
struct i64;

@public
let i64::MIN: i64 = -9223372036854775808_i64;

@public
let i64::MAX: i64 = 9223372036854775807_i64;

@public
func i64::zero(): i64 {
    return 0_i64;
}

@public
func i64::one(): i64 {
    return 1_i64;
}

@public
func i64::neg(value: i64): i64 {
    return -value;
}

@public
func i64::add(left: i64, right: i64): i64 {
    return left + right;
}

@public
func i64::sub(left: i64, right: i64): i64 {
    return left - right;
}

@public
func i64::mul(left: i64, right: i64): i64 {
    return left * right;
}

@public
func i64::div(left: i64, right: i64): i64 {
    return left / right;
}

@public
func i64::rem(left: i64, right: i64): i64 {
    return left % right;
}

@public
func i64::shl(left: i64, right: usize): i64 {
    return left << right;
}

@public
func i64::shr(left: i64, right: usize): i64 {
    return left >> right;
}

@public
func i64::eq(left: i64, right: i64): bool {
    return left == right;
}

@public
func i64::ne(left: i64, right: i64): bool {
    return left != right;
}

@public
func i64::lt(left: i64, right: i64): bool {
    return left < right;
}

@public
func i64::gt(left: i64, right: i64): bool {
    return left > right;
}

@public
func i64::le(left: i64, right: i64): bool {
    return left <= right;
}

@public
func i64::ge(left: i64, right: i64): bool {
    return left >= right;
}

@public
func i64::bit_or(left: i64, right: i64): i64 {
    return left | right;
}

@public
func i64::bit_and(left: i64, right: i64): i64 {
    return left & right;
}

@public
func i64::bit_xor(left: i64, right: i64): i64 {
    return left ^ right;
}

@public
func i64::bit_not(value: i64): i64 {
    return ~value;
}

@public
func i64::checked_add(left: i64, right: i64): Option$[i64] {
    if (right > 0_i64 && left > i64::MAX - right) {
        return Option$[i64]::None;
    }
    if (right < 0_i64 && left < i64::MIN - right) {
        return Option$[i64]::None;
    }
    return Option$[i64]::Some{ left + right };
}

@public
func i64::checked_sub(left: i64, right: i64): Option$[i64] {
    if (right < 0_i64 && left > i64::MAX + right) {
        return Option$[i64]::None;
    }
    if (right > 0_i64 && left < i64::MIN + right) {
        return Option$[i64]::None;
    }
    return Option$[i64]::Some{ left - right };
}

@public
func i64::checked_mul(left: i64, right: i64): Option$[i64] {
    if (left == 0_i64 || right == 0_i64) {
        return Option$[i64]::Some{ 0_i64 };
    }
    if ((left == i64::MIN && right == -1_i64) || (left == -1_i64 && right == i64::MIN)) {
        return Option$[i64]::None;
    }
    let prod: i64 = left * right;
    if (prod / left != right) {
        return Option$[i64]::None;
    }
    return Option$[i64]::Some{ prod };
}

@public
func i64::checked_div(left: i64, right: i64): Option$[i64] {
    if (right == 0_i64 || (left == i64::MIN && right == -1_i64)) {
        return Option$[i64]::None;
    }
    return Option$[i64]::Some{ left / right };
}

@public
func i64::checked_rem(left: i64, right: i64): Option$[i64] {
    if (right == 0_i64 || (left == i64::MIN && right == -1_i64)) {
        return Option$[i64]::None;
    }
    return Option$[i64]::Some{ left % right };
}

@public
func i64::saturating_add(left: i64, right: i64): i64 {
    if (right > 0_i64 && left > i64::MAX - right) {
        return i64::MAX;
    }
    if (right < 0_i64 && left < i64::MIN - right) {
        return i64::MIN;
    }
    return left + right;
}

@public
func i64::saturating_sub(left: i64, right: i64): i64 {
    if (right < 0_i64 && left > i64::MAX + right) {
        return i64::MAX;
    }
    if (right > 0_i64 && left < i64::MIN + right) {
        return i64::MIN;
    }
    return left - right;
}

@public
func i64::saturating_mul(left: i64, right: i64): i64 {
    let checked: Option$[i64] = i64::checked_mul(left, right);
    if (checked is Option$[i64]::Some) {
        return checked as Option$[i64]::Some;
    }
    if ((left < 0_i64) == (right < 0_i64)) {
        return i64::MAX;
    }
    return i64::MIN;
}

@public
@intrinsic
func i64::atomic_load_relaxed(ptr: &readonly i64): i64;

@public
@intrinsic
func i64::atomic_load_acquire(ptr: &readonly i64): i64;

@public
@intrinsic
func i64::atomic_load_seq_cst(ptr: &readonly i64): i64;

@public
@intrinsic
func i64::atomic_store_relaxed(ptr: &writeonly i64, value: i64);

@public
@intrinsic
func i64::atomic_store_release(ptr: &writeonly i64, value: i64);

@public
@intrinsic
func i64::atomic_store_seq_cst(ptr: &writeonly i64, value: i64);

@public
@intrinsic
func i64::atomic_swap_relaxed(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_swap_acquire(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_swap_release(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_swap_acq_rel(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_swap_seq_cst(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_add_relaxed(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_add_acquire(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_add_release(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_add_acq_rel(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_add_seq_cst(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_sub_relaxed(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_sub_acquire(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_sub_release(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_sub_acq_rel(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_sub_seq_cst(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_and_relaxed(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_and_acquire(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_and_release(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_and_acq_rel(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_and_seq_cst(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_or_relaxed(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_or_acquire(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_or_release(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_or_acq_rel(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_or_seq_cst(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_xor_relaxed(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_xor_acquire(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_xor_release(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_xor_acq_rel(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_fetch_xor_seq_cst(ptr: &i64, value: i64): i64;

@public
@intrinsic
func i64::atomic_cas_relaxed_relaxed(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_acquire_relaxed(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_acquire_acquire(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_release_relaxed(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_acq_rel_relaxed(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_acq_rel_acquire(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_seq_cst_relaxed(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_seq_cst_acquire(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_seq_cst_seq_cst(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_weak_relaxed_relaxed(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_weak_acquire_relaxed(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_weak_acquire_acquire(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_weak_release_relaxed(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_weak_acq_rel_relaxed(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_weak_acq_rel_acquire(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_weak_seq_cst_relaxed(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_weak_seq_cst_acquire(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];

@public
@intrinsic
func i64::atomic_cas_weak_seq_cst_seq_cst(ptr: &i64, expected: i64, desired: i64): Result$[i64, i64];
