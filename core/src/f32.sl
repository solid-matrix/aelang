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
func f32::neg(value: f32): f32 {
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
func f32::eq(left: f32, right: f32): bool {
    return left == right;
}

@public
func f32::ne(left: f32, right: f32): bool {
    return left != right;
}

@public
func f32::lt(left: f32, right: f32): bool {
    return left < right;
}

@public
func f32::gt(left: f32, right: f32): bool {
    return left > right;
}

@public
func f32::le(left: f32, right: f32): bool {
    return left <= right;
}

@public
func f32::ge(left: f32, right: f32): bool {
    return left >= right;
}
