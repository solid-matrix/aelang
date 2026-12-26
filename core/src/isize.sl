@public
@intrinsic
struct isize;

@public
let isize::MAX: isize = @itoi(isize, (~0u) >> 1u);

@public
let isize::MIN: isize = ~isize::MAX;

@public
func isize::zero(): isize {
    return 0i;
}

@public
func isize::one(): isize {
    return 1i;
}

@public
func isize::negate(value: isize): isize {
    return -value;
}

@public
func isize::add(left: isize, right: isize): isize {
    return left + right;
}

@public
func isize::sub(left: isize, right: isize): isize {
    return left - right;
}

@public
func isize::mul(left: isize, right: isize): isize {
    return left * right;
}

@public
func isize::div(left: isize, right: isize): isize {
    return left / right;
}

@public
func isize::rem(left: isize, right: isize): isize {
    return left % right;
}

@public
func isize::shift_left(left: isize, right: usize): isize {
    return left << right;
}

@public
func isize::shift_right(left: isize, right: usize): isize {
    return left >> right;
}

@public
func isize::equals(left: isize, right: isize): bool {
    return left == right;
}

@public
func isize::less_than(left: isize, right: isize): bool {
    return left < right;
}

@public
func isize::greater_than(left: isize, right: isize): bool {
    return left > right;
}

@public
func isize::less_or_equal(left: isize, right: isize): bool {
    return left <= right;
}

@public
func isize::greater_or_equal(left: isize, right: isize): bool {
    return left >= right;
}

@public
func isize::bit_or(left: isize, right: isize): isize {
    return left | right;
}

@public
func isize::bit_and(left: isize, right: isize): isize {
    return left & right;
}

@public
func isize::bit_xor(left: isize, right: isize): isize {
    return left ^ right;
}

@public
func isize::bit_not(value: isize): isize {
    return ~value;
}

@public
func isize::checked_add(left: isize, right: isize): Option$[isize] {
    if (right > 0i && left > isize::MAX - right) {
        return Option$[isize]::None;
    }
    if (right < 0i && left < isize::MIN - right) {
        return Option$[isize]::None;
    }
    return Option$[isize]::Some{ left + right };
}

@public
func isize::checked_sub(left: isize, right: isize): Option$[isize] {
    if (right < 0i && left > isize::MAX + right) {
        return Option$[isize]::None;
    }
    if (right > 0i && left < isize::MIN + right) {
        return Option$[isize]::None;
    }
    return Option$[isize]::Some{ left - right };
}

@public
func isize::checked_mul(left: isize, right: isize): Option$[isize] {
    if (left == 0i || right == 0i) {
        return Option$[isize]::Some{ 0i };
    }
    if ((left == isize::MIN && right == -1i) || (left == -1i && right == isize::MIN)) {
        return Option$[isize]::None;
    }
    let prod = left * right;
    if (prod / left != right) {
        return Option$[isize]::None;
    }
    return Option$[isize]::Some{ prod };
}

@public
func isize::checked_div(left: isize, right: isize): Option$[isize] {
    if (right == 0i || (left == isize::MIN && right == -1i)) {
        return Option$[isize]::None;
    }
    return Option$[isize]::Some{ left / right };
}

@public
func isize::checked_rem(left: isize, right: isize): Option$[isize] {
    if (right == 0i || (left == isize::MIN && right == -1i)) {
        return Option$[isize]::None;
    }
    return Option$[isize]::Some{ left % right };
}

@public
func isize::saturating_add(left: isize, right: isize): isize {
    if (right > 0i && left > isize::MAX - right) {
        return isize::MAX;
    }
    if (right < 0i && left < isize::MIN - right) {
        return isize::MIN;
    }
    return left + right;
}

@public
func isize::saturating_sub(left: isize, right: isize): isize {
    if (right < 0i && left > isize::MAX + right) {
        return isize::MAX;
    }
    if (right > 0i && left < isize::MIN + right) {
        return isize::MIN;
    }
    return left - right;
}

@public
func isize::saturating_mul(left: isize, right: isize): isize {
    let checked = isize::checked_mul(left, right);
    if (checked is Option$[isize]::Some) {
        return checked as Option$[isize]::Some;
    }
    if ((left < 0i) == (right < 0i)) {
        return isize::MAX;
    }
    return isize::MIN;
}

@public
func isize::format(w: &io::Writer, value: isize, spec: String): Status$[Error] {
    return fmt_i64_core(w, @itoi(i64, value), spec);
}

@public
func isize::parse(s: String, spec: String): Result$[isize, Error] {
    let max_pos = @itoi(u64, isize::MAX);
    let res = parse_i64_bounded(s, spec, max_pos, max_pos + 1_u64);
    if (res is Result$[i64, Error]::Err) {
        return Result$[isize, Error]::Err{ res as Result$[i64, Error]::Err };
    }
    return Result$[isize, Error]::Ok{ @itoi(isize, res as Result$[i64, Error]::Ok) };
}

@public
func isize::from_random_bytes(bytes: Slice$[u8]): isize {
    return @bitcast(isize, usize::from_random_bytes(bytes));
}

@public
@intrinsic
func isize::atomic_load_relaxed(ptr: &readonly isize): isize;

@public
@intrinsic
func isize::atomic_load_acquire(ptr: &readonly isize): isize;

@public
@intrinsic
func isize::atomic_load_seq_cst(ptr: &readonly isize): isize;

@public
@intrinsic
func isize::atomic_store_relaxed(ptr: &writeonly isize, value: isize);

@public
@intrinsic
func isize::atomic_store_release(ptr: &writeonly isize, value: isize);

@public
@intrinsic
func isize::atomic_store_seq_cst(ptr: &writeonly isize, value: isize);

@public
@intrinsic
func isize::atomic_swap_relaxed(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_swap_acquire(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_swap_release(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_swap_acq_rel(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_swap_seq_cst(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_add_relaxed(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_add_acquire(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_add_release(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_add_acq_rel(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_add_seq_cst(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_sub_relaxed(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_sub_acquire(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_sub_release(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_sub_acq_rel(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_sub_seq_cst(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_and_relaxed(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_and_acquire(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_and_release(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_and_acq_rel(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_and_seq_cst(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_or_relaxed(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_or_acquire(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_or_release(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_or_acq_rel(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_or_seq_cst(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_xor_relaxed(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_xor_acquire(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_xor_release(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_xor_acq_rel(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_fetch_xor_seq_cst(ptr: &isize, value: isize): isize;

@public
@intrinsic
func isize::atomic_cas_relaxed_relaxed(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_acquire_relaxed(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_acquire_acquire(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_release_relaxed(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_acq_rel_relaxed(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_acq_rel_acquire(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_seq_cst_relaxed(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_seq_cst_acquire(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_seq_cst_seq_cst(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_weak_relaxed_relaxed(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_weak_acquire_relaxed(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_weak_acquire_acquire(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_weak_release_relaxed(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_weak_acq_rel_relaxed(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_weak_acq_rel_acquire(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_weak_seq_cst_relaxed(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_weak_seq_cst_acquire(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];

@public
@intrinsic
func isize::atomic_cas_weak_seq_cst_seq_cst(ptr: &isize, expected: isize, desired: isize): Result$[isize, isize];
