@public
@intrinsic
struct f32;

@public
let f32::NAN: f32 = @bitcast(f32, 0x7FC0_0000_u32);

@public
let f32::INF: f32 = @bitcast(f32, 0x7F80_0000_u32);

@public
let f32::NEG_INF: f32 = @bitcast(f32, 0xFF80_0000_u32);

@public
let f32::MIN: f32 = @bitcast(f32, 0xFF7F_FFFF_u32);

@public
let f32::MAX: f32 = @bitcast(f32, 0x7F7F_FFFF_u32);

@public
func f32::zero(): f32 {
    return 0.0_f32;
}

@public
func f32::one(): f32 {
    return 1.0_f32;
}

@public
func f32::negate(value: f32): f32 {
    return -value;
}

@public
func f32::abs(value: f32): f32 {
    return @bitcast(f32, @bitcast(u32, value) & 0x7FFF_FFFF_u32);
}

@public
func f32::is_nan(value: f32): bool {
    return value != value;
}

@public
func f32::is_infinite(value: f32): bool {
    return value == f32::INF || value == f32::NEG_INF;
}

@public
func f32::is_finite(value: f32): bool {
    return !f32::is_nan(value) && !f32::is_infinite(value);
}

@public
func f32::add(left: f32, right: f32): f32 {
    return left + right;
}

@public
func f32::sub(left: f32, right: f32): f32 {
    return left - right;
}

@public
func f32::mul(left: f32, right: f32): f32 {
    return left * right;
}

@public
func f32::div(left: f32, right: f32): f32 {
    return left / right;
}

@public
func f32::equals(left: f32, right: f32): bool {
    return left == right;
}

@public
func f32::less_than(left: f32, right: f32): bool {
    return left < right;
}

@public
func f32::greater_than(left: f32, right: f32): bool {
    return left > right;
}

@public
func f32::less_or_equal(left: f32, right: f32): bool {
    return left <= right;
}

@public
func f32::greater_or_equal(left: f32, right: f32): bool {
    return left >= right;
}

@public
func f32::format(w: &io::Writer, value: f32, spec: String): Status$[Error] {
    return fmt_float_core(w, @ftof(f64, value), 7u, 7_i32, spec);
}

@public
func f32::parse(s: String, spec: String): Result$[f32, Error] {
    let res = parse_f64_core(s, spec);
    if (res is Result$[f64, Error]::Err) {
        return Result$[f32, Error]::Err{ res as Result$[f64, Error]::Err };
    }
    return Result$[f32, Error]::Ok{ @ftof(f32, res as Result$[f64, Error]::Ok) };
}

@public
func f32::from_random_bytes(bytes: Slice$[u8]): f32 {
    let bits = u32::from_random_bytes(bytes);
    return @itof(f32, bits >> 8u) * (1.0_f32 / 16777216.0_f32);
}
