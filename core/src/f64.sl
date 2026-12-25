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
func f64::neg(value: f64): f64 {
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
func f64::eq(left: f64, right: f64): bool {
    return left == right;
}

@public
func f64::ne(left: f64, right: f64): bool {
    return left != right;
}

@public
func f64::lt(left: f64, right: f64): bool {
    return left < right;
}

@public
func f64::gt(left: f64, right: f64): bool {
    return left > right;
}

@public
func f64::le(left: f64, right: f64): bool {
    return left <= right;
}

@public
func f64::ge(left: f64, right: f64): bool {
    return left >= right;
}
