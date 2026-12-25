@public
@intrinsic
struct i32;

@public
let i32::MIN: i32 = -2147483648_i32;

@public
let i32::MAX: i32 = 2147483647_i32;

@public
func i32::zero(): i32 {
    return 0_i32;
}

@public
func i32::one(): i32 {
    return 1_i32;
}

@public
func i32::neg(value: i32): i32 {
    return -value;
}

@public
func i32::add(left: i32, right: i32): i32 {
    return left + right;
}

@public
func i32::sub(left: i32, right: i32): i32 {
    return left - right;
}

@public
func i32::mul(left: i32, right: i32): i32 {
    return left * right;
}

@public
func i32::div(left: i32, right: i32): i32 {
    return left / right;
}

@public
func i32::rem(left: i32, right: i32): i32 {
    return left % right;
}

@public
func i32::shl(left: i32, right: usize): i32 {
    return left << right;
}

@public
func i32::shr(left: i32, right: usize): i32 {
    return left >> right;
}

@public
func i32::eq(left: i32, right: i32): bool {
    return left == right;
}

@public
func i32::ne(left: i32, right: i32): bool {
    return left != right;
}

@public
func i32::lt(left: i32, right: i32): bool {
    return left < right;
}

@public
func i32::gt(left: i32, right: i32): bool {
    return left > right;
}

@public
func i32::le(left: i32, right: i32): bool {
    return left <= right;
}

@public
func i32::ge(left: i32, right: i32): bool {
    return left >= right;
}

@public
func i32::bit_or(left: i32, right: i32): i32 {
    return left | right;
}

@public
func i32::bit_and(left: i32, right: i32): i32 {
    return left & right;
}

@public
func i32::bit_xor(left: i32, right: i32): i32 {
    return left ^ right;
}

@public
func i32::bit_not(value: i32): i32 {
    return ~value;
}

@public
func i32::checked_add(left: i32, right: i32): Option$[i32] {
    if (right > 0_i32 && left > i32::MAX - right) {
        return Option$[i32]::None;
    }
    if (right < 0_i32 && left < i32::MIN - right) {
        return Option$[i32]::None;
    }
    return Option$[i32]::Some{ left + right };
}

@public
func i32::checked_sub(left: i32, right: i32): Option$[i32] {
    if (right < 0_i32 && left > i32::MAX + right) {
        return Option$[i32]::None;
    }
    if (right > 0_i32 && left < i32::MIN + right) {
        return Option$[i32]::None;
    }
    return Option$[i32]::Some{ left - right };
}

@public
func i32::checked_mul(left: i32, right: i32): Option$[i32] {
    if (left == 0_i32 || right == 0_i32) {
        return Option$[i32]::Some{ 0_i32 };
    }
    if ((left == i32::MIN && right == -1_i32) || (left == -1_i32 && right == i32::MIN)) {
        return Option$[i32]::None;
    }
    let prod: i32 = left * right;
    if (prod / left != right) {
        return Option$[i32]::None;
    }
    return Option$[i32]::Some{ prod };
}

@public
func i32::checked_div(left: i32, right: i32): Option$[i32] {
    if (right == 0_i32 || (left == i32::MIN && right == -1_i32)) {
        return Option$[i32]::None;
    }
    return Option$[i32]::Some{ left / right };
}

@public
func i32::checked_rem(left: i32, right: i32): Option$[i32] {
    if (right == 0_i32 || (left == i32::MIN && right == -1_i32)) {
        return Option$[i32]::None;
    }
    return Option$[i32]::Some{ left % right };
}

@public
func i32::saturating_add(left: i32, right: i32): i32 {
    if (right > 0_i32 && left > i32::MAX - right) {
        return i32::MAX;
    }
    if (right < 0_i32 && left < i32::MIN - right) {
        return i32::MIN;
    }
    return left + right;
}

@public
func i32::saturating_sub(left: i32, right: i32): i32 {
    if (right < 0_i32 && left > i32::MAX + right) {
        return i32::MAX;
    }
    if (right > 0_i32 && left < i32::MIN + right) {
        return i32::MIN;
    }
    return left - right;
}

@public
func i32::saturating_mul(left: i32, right: i32): i32 {
    let checked: Option$[i32] = i32::checked_mul(left, right);
    if (checked is Option$[i32]::Some) {
        return checked as Option$[i32]::Some;
    }
    if ((left < 0_i32) == (right < 0_i32)) {
        return i32::MAX;
    }
    return i32::MIN;
}

@public
@intrinsic
func i32::atomic_load_relaxed(ptr: &readonly i32): i32;

@public
@intrinsic
func i32::atomic_load_acquire(ptr: &readonly i32): i32;

@public
@intrinsic
func i32::atomic_load_seq_cst(ptr: &readonly i32): i32;

@public
@intrinsic
func i32::atomic_store_relaxed(ptr: &writeonly i32, value: i32);

@public
@intrinsic
func i32::atomic_store_release(ptr: &writeonly i32, value: i32);

@public
@intrinsic
func i32::atomic_store_seq_cst(ptr: &writeonly i32, value: i32);

@public
@intrinsic
func i32::atomic_swap_relaxed(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_swap_acquire(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_swap_release(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_swap_acq_rel(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_swap_seq_cst(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_add_relaxed(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_add_acquire(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_add_release(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_add_acq_rel(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_add_seq_cst(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_sub_relaxed(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_sub_acquire(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_sub_release(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_sub_acq_rel(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_sub_seq_cst(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_and_relaxed(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_and_acquire(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_and_release(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_and_acq_rel(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_and_seq_cst(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_or_relaxed(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_or_acquire(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_or_release(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_or_acq_rel(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_or_seq_cst(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_xor_relaxed(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_xor_acquire(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_xor_release(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_xor_acq_rel(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_fetch_xor_seq_cst(ptr: &i32, value: i32): i32;

@public
@intrinsic
func i32::atomic_cas_relaxed_relaxed(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_acquire_relaxed(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_acquire_acquire(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_release_relaxed(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_acq_rel_relaxed(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_acq_rel_acquire(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_seq_cst_relaxed(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_seq_cst_acquire(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_seq_cst_seq_cst(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_weak_relaxed_relaxed(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_weak_acquire_relaxed(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_weak_acquire_acquire(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_weak_release_relaxed(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_weak_acq_rel_relaxed(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_weak_acq_rel_acquire(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_weak_seq_cst_relaxed(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_weak_seq_cst_acquire(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];

@public
@intrinsic
func i32::atomic_cas_weak_seq_cst_seq_cst(ptr: &i32, expected: i32, desired: i32): Result$[i32, i32];
