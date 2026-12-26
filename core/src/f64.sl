@public
@intrinsic
struct f64;

@public
let f64::NAN: f64 = @bitcast(f64, 0x7FF8_0000_0000_0000_u64);

@public
let f64::INF: f64 = @bitcast(f64, 0x7FF0_0000_0000_0000_u64);

@public
let f64::NEG_INF: f64 = @bitcast(f64, 0xFFF0_0000_0000_0000_u64);

@public
let f64::MIN: f64 = @bitcast(f64, 0xFFEF_FFFF_FFFF_FFFF_u64);

@public
let f64::MAX: f64 = @bitcast(f64, 0x7FEF_FFFF_FFFF_FFFF_u64);

@public
func f64::zero(): f64 {
    return 0.0_f64;
}

@public
func f64::one(): f64 {
    return 1.0_f64;
}

@public
func f64::negate(value: f64): f64 {
    return -value;
}

@public
func f64::abs(value: f64): f64 {
    return @bitcast(f64, @bitcast(u64, value) & 0x7FFF_FFFF_FFFF_FFFF_u64);
}

@public
func f64::is_nan(value: f64): bool {
    return value != value;
}

@public
func f64::is_infinite(value: f64): bool {
    return value == f64::INF || value == f64::NEG_INF;
}

@public
func f64::is_finite(value: f64): bool {
    return !f64::is_nan(value) && !f64::is_infinite(value);
}

@public
func f64::add(left: f64, right: f64): f64 {
    return left + right;
}

@public
func f64::sub(left: f64, right: f64): f64 {
    return left - right;
}

@public
func f64::mul(left: f64, right: f64): f64 {
    return left * right;
}

@public
func f64::div(left: f64, right: f64): f64 {
    return left / right;
}

@public
func f64::equals(left: f64, right: f64): bool {
    return left == right;
}

@public
func f64::less_than(left: f64, right: f64): bool {
    return left < right;
}

@public
func f64::greater_than(left: f64, right: f64): bool {
    return left > right;
}

@public
func f64::less_or_equal(left: f64, right: f64): bool {
    return left <= right;
}

@public
func f64::greater_or_equal(left: f64, right: f64): bool {
    return left >= right;
}

@public
func f64::format(w: &io::Writer, value: f64, spec: String): Status$[Error] {
    return fmt_float_core(w, value, 15u, 15_i32, spec);
}

@public
func f64::parse(s: String, spec: String): Result$[f64, Error] {
    return parse_f64_core(s, spec);
}

@public
func f64::from_random_bytes(bytes: Slice$[u8]): f64 {
    let bits = u64::from_random_bytes(bytes);
    return @itof(f64, bits >> 11u) * (1.0_f64 / 9007199254740992.0_f64);
}
