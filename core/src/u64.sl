@public
@intrinsic
struct u64;

@public
let u64::MIN: u64 = 0_u64;

@public
let u64::MAX: u64 = 18446744073709551615_u64;

@public
func u64::zero(): u64 {
    return 0_u64;
}

@public
func u64::one(): u64 {
    return 1_u64;
}

@public
func u64::add(left: u64, right: u64): u64 {
    return left + right;
}

@public
func u64::sub(left: u64, right: u64): u64 {
    return left - right;
}

@public
func u64::mul(left: u64, right: u64): u64 {
    return left * right;
}

@public
func u64::div(left: u64, right: u64): u64 {
    return left / right;
}

@public
func u64::rem(left: u64, right: u64): u64 {
    return left % right;
}

@public
func u64::shl(left: u64, right: usize): u64 {
    return left << right;
}

@public
func u64::shr(left: u64, right: usize): u64 {
    return left >> right;
}

@public
func u64::eq(left: u64, right: u64): bool {
    return left == right;
}

@public
func u64::ne(left: u64, right: u64): bool {
    return left != right;
}

@public
func u64::lt(left: u64, right: u64): bool {
    return left < right;
}

@public
func u64::gt(left: u64, right: u64): bool {
    return left > right;
}

@public
func u64::le(left: u64, right: u64): bool {
    return left <= right;
}

@public
func u64::ge(left: u64, right: u64): bool {
    return left >= right;
}

@public
func u64::bit_or(left: u64, right: u64): u64 {
    return left | right;
}

@public
func u64::bit_and(left: u64, right: u64): u64 {
    return left & right;
}

@public
func u64::bit_xor(left: u64, right: u64): u64 {
    return left ^ right;
}

@public
func u64::bit_not(value: u64): u64 {
    return ~value;
}

@public
func u64::checked_add(left: u64, right: u64): Option$[u64] {
    let sum: u64 = left + right;
    if (sum < left) {
        return Option$[u64]::None;
    }
    return Option$[u64]::Some{ sum };
}

@public
func u64::checked_sub(left: u64, right: u64): Option$[u64] {
    if (left < right) {
        return Option$[u64]::None;
    }
    return Option$[u64]::Some{ left - right };
}

@public
func u64::checked_mul(left: u64, right: u64): Option$[u64] {
    if (left == 0_u64 || right == 0_u64) {
        return Option$[u64]::Some{ 0_u64 };
    }
    let prod: u64 = left * right;
    if (prod / left != right) {
        return Option$[u64]::None;
    }
    return Option$[u64]::Some{ prod };
}

@public
func u64::checked_div(left: u64, right: u64): Option$[u64] {
    if (right == 0_u64) {
        return Option$[u64]::None;
    }
    return Option$[u64]::Some{ left / right };
}

@public
func u64::checked_rem(left: u64, right: u64): Option$[u64] {
    if (right == 0_u64) {
        return Option$[u64]::None;
    }
    return Option$[u64]::Some{ left % right };
}

@public
func u64::saturating_add(left: u64, right: u64): u64 {
    let sum: u64 = left + right;
    if (sum < left) {
        return u64::MAX;
    }
    return sum;
}

@public
func u64::saturating_sub(left: u64, right: u64): u64 {
    if (left < right) {
        return u64::MIN;
    }
    return left - right;
}

@public
func u64::saturating_mul(left: u64, right: u64): u64 {
    let checked: Option$[u64] = u64::checked_mul(left, right);
    if (checked is Option$[u64]::None) {
        return u64::MAX;
    }
    return checked as Option$[u64]::Some;
}

@public
@intrinsic
func u64::count_ones(value: u64): u32;

@public
@intrinsic
func u64::leading_zeros(value: u64): u32;

@public
@intrinsic
func u64::trailing_zeros(value: u64): u32;

@public
@intrinsic
func u64::byte_swap(value: u64): u64;

@public
@intrinsic
func u64::atomic_load_relaxed(ptr: &readonly u64): u64;

@public
@intrinsic
func u64::atomic_load_acquire(ptr: &readonly u64): u64;

@public
@intrinsic
func u64::atomic_load_seq_cst(ptr: &readonly u64): u64;

@public
@intrinsic
func u64::atomic_store_relaxed(ptr: &writeonly u64, value: u64);

@public
@intrinsic
func u64::atomic_store_release(ptr: &writeonly u64, value: u64);

@public
@intrinsic
func u64::atomic_store_seq_cst(ptr: &writeonly u64, value: u64);

@public
@intrinsic
func u64::atomic_swap_relaxed(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_swap_acquire(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_swap_release(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_swap_acq_rel(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_swap_seq_cst(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_add_relaxed(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_add_acquire(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_add_release(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_add_acq_rel(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_add_seq_cst(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_sub_relaxed(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_sub_acquire(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_sub_release(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_sub_acq_rel(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_sub_seq_cst(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_and_relaxed(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_and_acquire(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_and_release(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_and_acq_rel(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_and_seq_cst(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_or_relaxed(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_or_acquire(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_or_release(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_or_acq_rel(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_or_seq_cst(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_xor_relaxed(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_xor_acquire(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_xor_release(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_xor_acq_rel(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_fetch_xor_seq_cst(ptr: &u64, value: u64): u64;

@public
@intrinsic
func u64::atomic_cas_relaxed_relaxed(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_acquire_relaxed(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_acquire_acquire(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_release_relaxed(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_acq_rel_relaxed(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_acq_rel_acquire(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_seq_cst_relaxed(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_seq_cst_acquire(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_seq_cst_seq_cst(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_weak_relaxed_relaxed(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_weak_acquire_relaxed(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_weak_acquire_acquire(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_weak_release_relaxed(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_weak_acq_rel_relaxed(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_weak_acq_rel_acquire(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_weak_seq_cst_relaxed(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_weak_seq_cst_acquire(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];

@public
@intrinsic
func u64::atomic_cas_weak_seq_cst_seq_cst(ptr: &u64, expected: u64, desired: u64): Result$[u64, u64];
