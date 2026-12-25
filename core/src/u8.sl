@public
@intrinsic
struct u8;

@public
let u8::MIN: u8 = 0_u8;

@public
let u8::MAX: u8 = 255_u8;

@public
func u8::zero(): u8 {
    return 0_u8;
}

@public
func u8::one(): u8 {
    return 1_u8;
}

@public
func u8::add(left: u8, right: u8): u8 {
    return left + right;
}

@public
func u8::sub(left: u8, right: u8): u8 {
    return left - right;
}

@public
func u8::mul(left: u8, right: u8): u8 {
    return left * right;
}

@public
func u8::div(left: u8, right: u8): u8 {
    return left / right;
}

@public
func u8::rem(left: u8, right: u8): u8 {
    return left % right;
}

@public
func u8::shl(left: u8, right: usize): u8 {
    return left << right;
}

@public
func u8::shr(left: u8, right: usize): u8 {
    return left >> right;
}

@public
func u8::eq(left: u8, right: u8): bool {
    return left == right;
}

@public
func u8::ne(left: u8, right: u8): bool {
    return left != right;
}

@public
func u8::lt(left: u8, right: u8): bool {
    return left < right;
}

@public
func u8::gt(left: u8, right: u8): bool {
    return left > right;
}

@public
func u8::le(left: u8, right: u8): bool {
    return left <= right;
}

@public
func u8::ge(left: u8, right: u8): bool {
    return left >= right;
}

@public
func u8::bit_or(left: u8, right: u8): u8 {
    return left | right;
}

@public
func u8::bit_and(left: u8, right: u8): u8 {
    return left & right;
}

@public
func u8::bit_xor(left: u8, right: u8): u8 {
    return left ^ right;
}

@public
func u8::bit_not(value: u8): u8 {
    return ~value;
}

@public
func u8::checked_add(left: u8, right: u8): Option$[u8] {
    let sum: u8 = left + right;
    if (sum < left) {
        return Option$[u8]::None;
    }
    return Option$[u8]::Some{ sum };
}

@public
func u8::checked_sub(left: u8, right: u8): Option$[u8] {
    if (left < right) {
        return Option$[u8]::None;
    }
    return Option$[u8]::Some{ left - right };
}

@public
func u8::checked_mul(left: u8, right: u8): Option$[u8] {
    if (left == 0_u8 || right == 0_u8) {
        return Option$[u8]::Some{ 0_u8 };
    }
    let prod: u8 = left * right;
    if (prod / left != right) {
        return Option$[u8]::None;
    }
    return Option$[u8]::Some{ prod };
}

@public
func u8::checked_div(left: u8, right: u8): Option$[u8] {
    if (right == 0_u8) {
        return Option$[u8]::None;
    }
    return Option$[u8]::Some{ left / right };
}

@public
func u8::checked_rem(left: u8, right: u8): Option$[u8] {
    if (right == 0_u8) {
        return Option$[u8]::None;
    }
    return Option$[u8]::Some{ left % right };
}

@public
func u8::saturating_add(left: u8, right: u8): u8 {
    let sum: u8 = left + right;
    if (sum < left) {
        return u8::MAX;
    }
    return sum;
}

@public
func u8::saturating_sub(left: u8, right: u8): u8 {
    if (left < right) {
        return u8::MIN;
    }
    return left - right;
}

@public
func u8::saturating_mul(left: u8, right: u8): u8 {
    let checked: Option$[u8] = u8::checked_mul(left, right);
    if (checked is Option$[u8]::None) {
        return u8::MAX;
    }
    return checked as Option$[u8]::Some;
}

@public
@intrinsic
func u8::count_ones(value: u8): u32;

@public
@intrinsic
func u8::leading_zeros(value: u8): u32;

@public
@intrinsic
func u8::trailing_zeros(value: u8): u32;

@public
func u8::byte_swap(value: u8): u8 {
    return value;
}

@public
@intrinsic
func u8::atomic_load_relaxed(ptr: &readonly u8): u8;

@public
@intrinsic
func u8::atomic_load_acquire(ptr: &readonly u8): u8;

@public
@intrinsic
func u8::atomic_load_seq_cst(ptr: &readonly u8): u8;

@public
@intrinsic
func u8::atomic_store_relaxed(ptr: &writeonly u8, value: u8);

@public
@intrinsic
func u8::atomic_store_release(ptr: &writeonly u8, value: u8);

@public
@intrinsic
func u8::atomic_store_seq_cst(ptr: &writeonly u8, value: u8);

@public
@intrinsic
func u8::atomic_swap_relaxed(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_swap_acquire(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_swap_release(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_swap_acq_rel(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_swap_seq_cst(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_add_relaxed(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_add_acquire(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_add_release(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_add_acq_rel(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_add_seq_cst(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_sub_relaxed(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_sub_acquire(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_sub_release(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_sub_acq_rel(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_sub_seq_cst(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_and_relaxed(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_and_acquire(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_and_release(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_and_acq_rel(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_and_seq_cst(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_or_relaxed(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_or_acquire(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_or_release(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_or_acq_rel(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_or_seq_cst(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_xor_relaxed(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_xor_acquire(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_xor_release(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_xor_acq_rel(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_fetch_xor_seq_cst(ptr: &u8, value: u8): u8;

@public
@intrinsic
func u8::atomic_cas_relaxed_relaxed(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_acquire_relaxed(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_acquire_acquire(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_release_relaxed(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_acq_rel_relaxed(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_acq_rel_acquire(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_seq_cst_relaxed(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_seq_cst_acquire(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_seq_cst_seq_cst(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_weak_relaxed_relaxed(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_weak_acquire_relaxed(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_weak_acquire_acquire(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_weak_release_relaxed(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_weak_acq_rel_relaxed(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_weak_acq_rel_acquire(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_weak_seq_cst_relaxed(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_weak_seq_cst_acquire(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];

@public
@intrinsic
func u8::atomic_cas_weak_seq_cst_seq_cst(ptr: &u8, expected: u8, desired: u8): Result$[u8, u8];
