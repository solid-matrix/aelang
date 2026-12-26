@public
@intrinsic
struct bool;

@public
@intrinsic
let true: bool;

@public
@intrinsic
let false: bool;

@public
func bool::not(value: bool): bool {
    return !value;
}

@public
func bool::equals(left: bool, right: bool): bool {
    return left == right;
}

@public
func bool::format(w: &io::Writer, value: bool, spec: String): Status$[Error] {
    if (spec.length != 0u) {
        return Status$[Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    if (value) {
        return io::Writer::write_string(w, "true");
    }
    return io::Writer::write_string(w, "false");
}

@public
func bool::from_random_bytes(bytes: Slice$[u8]): bool {
    if (bytes.length < 1u) {
        trap(@location("bool::from_random_bytes requires at least 1 byte"));
    }
    return (*Slice$[u8]::at(bytes, 0u) & 1_u8) != 0_u8;
}

@public
@intrinsic
func bool::atomic_load_relaxed(ptr: &readonly bool): bool;

@public
@intrinsic
func bool::atomic_load_acquire(ptr: &readonly bool): bool;

@public
@intrinsic
func bool::atomic_load_seq_cst(ptr: &readonly bool): bool;

@public
@intrinsic
func bool::atomic_store_relaxed(ptr: &writeonly bool, value: bool);

@public
@intrinsic
func bool::atomic_store_release(ptr: &writeonly bool, value: bool);

@public
@intrinsic
func bool::atomic_store_seq_cst(ptr: &writeonly bool, value: bool);

@public
@intrinsic
func bool::atomic_swap_relaxed(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_swap_acquire(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_swap_release(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_swap_acq_rel(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_swap_seq_cst(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_and_relaxed(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_and_acquire(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_and_release(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_and_acq_rel(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_and_seq_cst(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_or_relaxed(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_or_acquire(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_or_release(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_or_acq_rel(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_or_seq_cst(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_xor_relaxed(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_xor_acquire(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_xor_release(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_xor_acq_rel(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_fetch_xor_seq_cst(ptr: &bool, value: bool): bool;

@public
@intrinsic
func bool::atomic_cas_relaxed_relaxed(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_acquire_relaxed(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_acquire_acquire(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_release_relaxed(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_acq_rel_relaxed(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_acq_rel_acquire(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_seq_cst_relaxed(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_seq_cst_acquire(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_seq_cst_seq_cst(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_weak_relaxed_relaxed(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_weak_acquire_relaxed(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_weak_acquire_acquire(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_weak_release_relaxed(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_weak_acq_rel_relaxed(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_weak_acq_rel_acquire(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_weak_seq_cst_relaxed(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_weak_seq_cst_acquire(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];

@public
@intrinsic
func bool::atomic_cas_weak_seq_cst_seq_cst(ptr: &bool, expected: bool, desired: bool): Result$[bool, bool];
