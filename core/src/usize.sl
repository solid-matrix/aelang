@public
@intrinsic
struct usize;

@public
let usize::MIN: usize = 0u;

@public
let usize::MAX: usize = ~0u;

@public
func usize::zero(): usize {
    return 0u;
}

@public
func usize::one(): usize {
    return 1u;
}

@public
func usize::add(left: usize, right: usize): usize {
    return left + right;
}

@public
func usize::sub(left: usize, right: usize): usize {
    return left - right;
}

@public
func usize::mul(left: usize, right: usize): usize {
    return left * right;
}

@public
func usize::div(left: usize, right: usize): usize {
    return left / right;
}

@public
func usize::rem(left: usize, right: usize): usize {
    return left % right;
}

@public
func usize::shift_left(left: usize, right: usize): usize {
    return left << right;
}

@public
func usize::shift_right(left: usize, right: usize): usize {
    return left >> right;
}

@public
func usize::equals(left: usize, right: usize): bool {
    return left == right;
}

@public
func usize::less_than(left: usize, right: usize): bool {
    return left < right;
}

@public
func usize::greater_than(left: usize, right: usize): bool {
    return left > right;
}

@public
func usize::less_or_equal(left: usize, right: usize): bool {
    return left <= right;
}

@public
func usize::greater_or_equal(left: usize, right: usize): bool {
    return left >= right;
}

@public
func usize::bit_or(left: usize, right: usize): usize {
    return left | right;
}

@public
func usize::bit_and(left: usize, right: usize): usize {
    return left & right;
}

@public
func usize::bit_xor(left: usize, right: usize): usize {
    return left ^ right;
}

@public
func usize::bit_not(value: usize): usize {
    return ~value;
}

@public
func usize::checked_add(left: usize, right: usize): Option$[usize] {
    let sum = left + right;
    if (sum < left) {
        return Option$[usize]::None;
    }
    return Option$[usize]::Some{ sum };
}

@public
func usize::checked_sub(left: usize, right: usize): Option$[usize] {
    if (left < right) {
        return Option$[usize]::None;
    }
    return Option$[usize]::Some{ left - right };
}

@public
func usize::checked_mul(left: usize, right: usize): Option$[usize] {
    if (left == 0u || right == 0u) {
        return Option$[usize]::Some{ 0u };
    }
    let prod = left * right;
    if (prod / left != right) {
        return Option$[usize]::None;
    }
    return Option$[usize]::Some{ prod };
}

@public
func usize::checked_div(left: usize, right: usize): Option$[usize] {
    if (right == 0u) {
        return Option$[usize]::None;
    }
    return Option$[usize]::Some{ left / right };
}

@public
func usize::checked_rem(left: usize, right: usize): Option$[usize] {
    if (right == 0u) {
        return Option$[usize]::None;
    }
    return Option$[usize]::Some{ left % right };
}

@public
func usize::saturating_add(left: usize, right: usize): usize {
    let sum = left + right;
    if (sum < left) {
        return usize::MAX;
    }
    return sum;
}

@public
func usize::saturating_sub(left: usize, right: usize): usize {
    if (left < right) {
        return usize::MIN;
    }
    return left - right;
}

@public
func usize::saturating_mul(left: usize, right: usize): usize {
    let checked = usize::checked_mul(left, right);
    if (checked is Option$[usize]::None) {
        return usize::MAX;
    }
    return checked as Option$[usize]::Some;
}

@public
func usize::is_power_of_two(value: usize): bool {
    return value != 0u && (value & (value - 1u)) == 0u;
}

@public
func usize::align_up(value: usize, align: usize): Option$[usize] {
    if (!usize::is_power_of_two(align)) {
        return Option$[usize]::None;
    }
    let mask = align - 1u;
    let added = usize::checked_add(value, mask);
    if (added is Option$[usize]::None) {
        return Option$[usize]::None;
    }
    return Option$[usize]::Some{ (added as Option$[usize]::Some) & ~mask };
}

@public
func usize::format(w: &io::Writer, value: usize, spec: String): Status$[Error] {
    return fmt_u64_core(w, false, @itoi(u64, value), spec);
}

@public
func usize::parse(s: String, spec: String): Result$[usize, Error] {
    let res = parse_u64_bounded(s, spec, @itoi(u64, usize::MAX));
    if (res is Result$[u64, Error]::Err) {
        return Result$[usize, Error]::Err{ res as Result$[u64, Error]::Err };
    }
    return Result$[usize, Error]::Ok{ @itoi(usize, res as Result$[u64, Error]::Ok) };
}

@public
func usize::from_random_bytes(bytes: Slice$[u8]): usize {
    if (bytes.length < @sizeof(usize)) {
        trap(@location("usize::from_random_bytes requires at least @sizeof(usize) bytes"));
    }
    return mem::unaligned_load$[usize](bytes.data);
}

@public
@intrinsic
func usize::count_ones(value: usize): u32;

@public
@intrinsic
func usize::leading_zeros(value: usize): u32;

@public
@intrinsic
func usize::trailing_zeros(value: usize): u32;

@public
@intrinsic
func usize::byte_swap(value: usize): usize;

@public
@intrinsic
func usize::atomic_load_relaxed(ptr: &readonly usize): usize;

@public
@intrinsic
func usize::atomic_load_acquire(ptr: &readonly usize): usize;

@public
@intrinsic
func usize::atomic_load_seq_cst(ptr: &readonly usize): usize;

@public
@intrinsic
func usize::atomic_store_relaxed(ptr: &writeonly usize, value: usize);

@public
@intrinsic
func usize::atomic_store_release(ptr: &writeonly usize, value: usize);

@public
@intrinsic
func usize::atomic_store_seq_cst(ptr: &writeonly usize, value: usize);

@public
@intrinsic
func usize::atomic_swap_relaxed(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_swap_acquire(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_swap_release(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_swap_acq_rel(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_swap_seq_cst(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_add_relaxed(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_add_acquire(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_add_release(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_add_acq_rel(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_add_seq_cst(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_sub_relaxed(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_sub_acquire(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_sub_release(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_sub_acq_rel(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_sub_seq_cst(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_and_relaxed(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_and_acquire(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_and_release(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_and_acq_rel(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_and_seq_cst(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_or_relaxed(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_or_acquire(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_or_release(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_or_acq_rel(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_or_seq_cst(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_xor_relaxed(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_xor_acquire(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_xor_release(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_xor_acq_rel(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_fetch_xor_seq_cst(ptr: &usize, value: usize): usize;

@public
@intrinsic
func usize::atomic_cas_relaxed_relaxed(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_acquire_relaxed(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_acquire_acquire(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_release_relaxed(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_acq_rel_relaxed(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_acq_rel_acquire(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_seq_cst_relaxed(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_seq_cst_acquire(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_seq_cst_seq_cst(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_weak_relaxed_relaxed(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_weak_acquire_relaxed(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_weak_acquire_acquire(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_weak_release_relaxed(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_weak_acq_rel_relaxed(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_weak_acq_rel_acquire(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_weak_seq_cst_relaxed(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_weak_seq_cst_acquire(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];

@public
@intrinsic
func usize::atomic_cas_weak_seq_cst_seq_cst(ptr: &usize, expected: usize, desired: usize): Result$[usize, usize];
