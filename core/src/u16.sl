@public
@intrinsic
struct u16;

@public
let u16::MIN: u16 = 0_u16;

@public
let u16::MAX: u16 = 65535_u16;

@public
func u16::zero(): u16 {
    return 0_u16;
}

@public
func u16::one(): u16 {
    return 1_u16;
}

@public
func u16::add(left: u16, right: u16): u16 {
    return left + right;
}

@public
func u16::sub(left: u16, right: u16): u16 {
    return left - right;
}

@public
func u16::mul(left: u16, right: u16): u16 {
    return left * right;
}

@public
func u16::div(left: u16, right: u16): u16 {
    return left / right;
}

@public
func u16::rem(left: u16, right: u16): u16 {
    return left % right;
}

@public
func u16::shift_left(left: u16, right: usize): u16 {
    return left << right;
}

@public
func u16::shift_right(left: u16, right: usize): u16 {
    return left >> right;
}

@public
func u16::equals(left: u16, right: u16): bool {
    return left == right;
}

@public
func u16::less_than(left: u16, right: u16): bool {
    return left < right;
}

@public
func u16::greater_than(left: u16, right: u16): bool {
    return left > right;
}

@public
func u16::less_or_equal(left: u16, right: u16): bool {
    return left <= right;
}

@public
func u16::greater_or_equal(left: u16, right: u16): bool {
    return left >= right;
}

@public
func u16::bit_or(left: u16, right: u16): u16 {
    return left | right;
}

@public
func u16::bit_and(left: u16, right: u16): u16 {
    return left & right;
}

@public
func u16::bit_xor(left: u16, right: u16): u16 {
    return left ^ right;
}

@public
func u16::bit_not(value: u16): u16 {
    return ~value;
}

@public
func u16::checked_add(left: u16, right: u16): Option$[u16] {
    let sum = left + right;
    if (sum < left) {
        return Option$[u16]::None;
    }
    return Option$[u16]::Some{ sum };
}

@public
func u16::checked_sub(left: u16, right: u16): Option$[u16] {
    if (left < right) {
        return Option$[u16]::None;
    }
    return Option$[u16]::Some{ left - right };
}

@public
func u16::checked_mul(left: u16, right: u16): Option$[u16] {
    if (left == 0_u16 || right == 0_u16) {
        return Option$[u16]::Some{ 0_u16 };
    }
    let prod = left * right;
    if (prod / left != right) {
        return Option$[u16]::None;
    }
    return Option$[u16]::Some{ prod };
}

@public
func u16::checked_div(left: u16, right: u16): Option$[u16] {
    if (right == 0_u16) {
        return Option$[u16]::None;
    }
    return Option$[u16]::Some{ left / right };
}

@public
func u16::checked_rem(left: u16, right: u16): Option$[u16] {
    if (right == 0_u16) {
        return Option$[u16]::None;
    }
    return Option$[u16]::Some{ left % right };
}

@public
func u16::saturating_add(left: u16, right: u16): u16 {
    let sum = left + right;
    if (sum < left) {
        return u16::MAX;
    }
    return sum;
}

@public
func u16::saturating_sub(left: u16, right: u16): u16 {
    if (left < right) {
        return u16::MIN;
    }
    return left - right;
}

@public
func u16::saturating_mul(left: u16, right: u16): u16 {
    let checked = u16::checked_mul(left, right);
    if (checked is Option$[u16]::None) {
        return u16::MAX;
    }
    return checked as Option$[u16]::Some;
}

@public
func u16::format(w: &io::Writer, value: u16, spec: String): Status$[Error] {
    return fmt_u64_core(w, false, @itoi(u64, value), spec);
}

@public
func u16::parse(s: String, spec: String): Result$[u16, Error] {
    let res = parse_u64_bounded(s, spec, @itoi(u64, u16::MAX));
    if (res is Result$[u64, Error]::Err) {
        return Result$[u16, Error]::Err{ res as Result$[u64, Error]::Err };
    }
    return Result$[u16, Error]::Ok{ @itoi(u16, res as Result$[u64, Error]::Ok) };
}

@public
func u16::from_random_bytes(bytes: Slice$[u8]): u16 {
    if (bytes.length < 2u) {
        trap(@location("u16::from_random_bytes requires at least 2 bytes"));
    }
    return mem::unaligned_load$[u16](bytes.data);
}

@public
@intrinsic
func u16::count_ones(value: u16): u32;

@public
@intrinsic
func u16::leading_zeros(value: u16): u32;

@public
@intrinsic
func u16::trailing_zeros(value: u16): u32;

@public
@intrinsic
func u16::byte_swap(value: u16): u16;

@public
@intrinsic
func u16::atomic_load_relaxed(ptr: &readonly u16): u16;

@public
@intrinsic
func u16::atomic_load_acquire(ptr: &readonly u16): u16;

@public
@intrinsic
func u16::atomic_load_seq_cst(ptr: &readonly u16): u16;

@public
@intrinsic
func u16::atomic_store_relaxed(ptr: &writeonly u16, value: u16);

@public
@intrinsic
func u16::atomic_store_release(ptr: &writeonly u16, value: u16);

@public
@intrinsic
func u16::atomic_store_seq_cst(ptr: &writeonly u16, value: u16);

@public
@intrinsic
func u16::atomic_swap_relaxed(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_swap_acquire(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_swap_release(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_swap_acq_rel(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_swap_seq_cst(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_add_relaxed(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_add_acquire(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_add_release(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_add_acq_rel(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_add_seq_cst(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_sub_relaxed(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_sub_acquire(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_sub_release(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_sub_acq_rel(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_sub_seq_cst(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_and_relaxed(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_and_acquire(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_and_release(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_and_acq_rel(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_and_seq_cst(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_or_relaxed(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_or_acquire(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_or_release(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_or_acq_rel(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_or_seq_cst(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_xor_relaxed(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_xor_acquire(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_xor_release(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_xor_acq_rel(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_fetch_xor_seq_cst(ptr: &u16, value: u16): u16;

@public
@intrinsic
func u16::atomic_cas_relaxed_relaxed(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_acquire_relaxed(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_acquire_acquire(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_release_relaxed(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_acq_rel_relaxed(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_acq_rel_acquire(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_seq_cst_relaxed(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_seq_cst_acquire(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_seq_cst_seq_cst(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_weak_relaxed_relaxed(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_weak_acquire_relaxed(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_weak_acquire_acquire(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_weak_release_relaxed(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_weak_acq_rel_relaxed(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_weak_acq_rel_acquire(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_weak_seq_cst_relaxed(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_weak_seq_cst_acquire(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];

@public
@intrinsic
func u16::atomic_cas_weak_seq_cst_seq_cst(ptr: &u16, expected: u16, desired: u16): Result$[u16, u16];
