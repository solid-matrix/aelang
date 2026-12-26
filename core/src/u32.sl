@public
@intrinsic
struct u32;

@public
let u32::MIN: u32 = 0_u32;

@public
let u32::MAX: u32 = 4294967295_u32;

@public
func u32::zero(): u32 {
    return 0_u32;
}

@public
func u32::one(): u32 {
    return 1_u32;
}

@public
func u32::add(left: u32, right: u32): u32 {
    return left + right;
}

@public
func u32::sub(left: u32, right: u32): u32 {
    return left - right;
}

@public
func u32::mul(left: u32, right: u32): u32 {
    return left * right;
}

@public
func u32::div(left: u32, right: u32): u32 {
    return left / right;
}

@public
func u32::rem(left: u32, right: u32): u32 {
    return left % right;
}

@public
func u32::shift_left(left: u32, right: usize): u32 {
    return left << right;
}

@public
func u32::shift_right(left: u32, right: usize): u32 {
    return left >> right;
}

@public
func u32::equals(left: u32, right: u32): bool {
    return left == right;
}

@public
func u32::less_than(left: u32, right: u32): bool {
    return left < right;
}

@public
func u32::greater_than(left: u32, right: u32): bool {
    return left > right;
}

@public
func u32::less_or_equal(left: u32, right: u32): bool {
    return left <= right;
}

@public
func u32::greater_or_equal(left: u32, right: u32): bool {
    return left >= right;
}

@public
func u32::bit_or(left: u32, right: u32): u32 {
    return left | right;
}

@public
func u32::bit_and(left: u32, right: u32): u32 {
    return left & right;
}

@public
func u32::bit_xor(left: u32, right: u32): u32 {
    return left ^ right;
}

@public
func u32::bit_not(value: u32): u32 {
    return ~value;
}

@public
func u32::checked_add(left: u32, right: u32): Option$[u32] {
    let sum = left + right;
    if (sum < left) {
        return Option$[u32]::None;
    }
    return Option$[u32]::Some{ sum };
}

@public
func u32::checked_sub(left: u32, right: u32): Option$[u32] {
    if (left < right) {
        return Option$[u32]::None;
    }
    return Option$[u32]::Some{ left - right };
}

@public
func u32::checked_mul(left: u32, right: u32): Option$[u32] {
    if (left == 0_u32 || right == 0_u32) {
        return Option$[u32]::Some{ 0_u32 };
    }
    let prod = left * right;
    if (prod / left != right) {
        return Option$[u32]::None;
    }
    return Option$[u32]::Some{ prod };
}

@public
func u32::checked_div(left: u32, right: u32): Option$[u32] {
    if (right == 0_u32) {
        return Option$[u32]::None;
    }
    return Option$[u32]::Some{ left / right };
}

@public
func u32::checked_rem(left: u32, right: u32): Option$[u32] {
    if (right == 0_u32) {
        return Option$[u32]::None;
    }
    return Option$[u32]::Some{ left % right };
}

@public
func u32::saturating_add(left: u32, right: u32): u32 {
    let sum = left + right;
    if (sum < left) {
        return u32::MAX;
    }
    return sum;
}

@public
func u32::saturating_sub(left: u32, right: u32): u32 {
    if (left < right) {
        return u32::MIN;
    }
    return left - right;
}

@public
func u32::saturating_mul(left: u32, right: u32): u32 {
    let checked = u32::checked_mul(left, right);
    if (checked is Option$[u32]::None) {
        return u32::MAX;
    }
    return checked as Option$[u32]::Some;
}

@public
func u32::format(w: &io::Writer, value: u32, spec: String): Status$[Error] {
    return fmt_u64_core(w, false, @itoi(u64, value), spec);
}

@public
func u32::parse(s: String, spec: String): Result$[u32, Error] {
    let res = parse_u64_bounded(s, spec, @itoi(u64, u32::MAX));
    if (res is Result$[u64, Error]::Err) {
        return Result$[u32, Error]::Err{ res as Result$[u64, Error]::Err };
    }
    return Result$[u32, Error]::Ok{ @itoi(u32, res as Result$[u64, Error]::Ok) };
}

@public
func u32::from_random_bytes(bytes: Slice$[u8]): u32 {
    if (bytes.length < 4u) {
        trap(@location("u32::from_random_bytes requires at least 4 bytes"));
    }
    return mem::unaligned_load$[u32](bytes.data);
}

@public
@intrinsic
func u32::count_ones(value: u32): u32;

@public
@intrinsic
func u32::leading_zeros(value: u32): u32;

@public
@intrinsic
func u32::trailing_zeros(value: u32): u32;

@public
@intrinsic
func u32::byte_swap(value: u32): u32;

@public
@intrinsic
func u32::atomic_load_relaxed(ptr: &readonly u32): u32;

@public
@intrinsic
func u32::atomic_load_acquire(ptr: &readonly u32): u32;

@public
@intrinsic
func u32::atomic_load_seq_cst(ptr: &readonly u32): u32;

@public
@intrinsic
func u32::atomic_store_relaxed(ptr: &writeonly u32, value: u32);

@public
@intrinsic
func u32::atomic_store_release(ptr: &writeonly u32, value: u32);

@public
@intrinsic
func u32::atomic_store_seq_cst(ptr: &writeonly u32, value: u32);

@public
@intrinsic
func u32::atomic_swap_relaxed(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_swap_acquire(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_swap_release(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_swap_acq_rel(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_swap_seq_cst(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_add_relaxed(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_add_acquire(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_add_release(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_add_acq_rel(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_add_seq_cst(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_sub_relaxed(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_sub_acquire(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_sub_release(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_sub_acq_rel(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_sub_seq_cst(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_and_relaxed(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_and_acquire(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_and_release(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_and_acq_rel(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_and_seq_cst(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_or_relaxed(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_or_acquire(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_or_release(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_or_acq_rel(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_or_seq_cst(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_xor_relaxed(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_xor_acquire(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_xor_release(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_xor_acq_rel(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_fetch_xor_seq_cst(ptr: &u32, value: u32): u32;

@public
@intrinsic
func u32::atomic_cas_relaxed_relaxed(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_acquire_relaxed(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_acquire_acquire(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_release_relaxed(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_acq_rel_relaxed(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_acq_rel_acquire(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_seq_cst_relaxed(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_seq_cst_acquire(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_seq_cst_seq_cst(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_weak_relaxed_relaxed(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_weak_acquire_relaxed(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_weak_acquire_acquire(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_weak_release_relaxed(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_weak_acq_rel_relaxed(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_weak_acq_rel_acquire(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_weak_seq_cst_relaxed(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_weak_seq_cst_acquire(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];

@public
@intrinsic
func u32::atomic_cas_weak_seq_cst_seq_cst(ptr: &u32, expected: u32, desired: u32): Result$[u32, u32];
