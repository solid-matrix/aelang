// Internal shared default formatting helpers for core primitive types (integers & IEEE 754 floats).
// Format specifiers are reserved for future design; currently only "" is accepted.

@internal
func fmt_write_repeat(w: &io::Writer, ch: u8, count: usize): Status$[Error] {
    let i = @var(0u);
    while (*i < count) {
        let st = io::Writer::write_byte(w, ch);
        if (Status$[Error]::is_err(st)) { return st; }
        set i = *i + 1u;
    }
    return Status$[Error]::Ok;
}

@internal
func fmt_u64_core(w: &io::Writer, negative: bool, mag: u64, spec: String): Status$[Error] {
    if (spec.length != 0u) {
        return Status$[Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    if (negative) {
        let st_neg = io::Writer::write_byte(w, 45_u8); // '-'
        if (Status$[Error]::is_err(st_neg)) { return st_neg; }
    }
    if (mag == 0_u64) {
        return io::Writer::write_byte(w, 48_u8); // '0'
    }
    let rev = @var_uninit([20u]u8);
    let len = @var(0u);
    let n = @var(mag);
    while (*n > 0_u64) {
        set rev[*len] = @itoi(u8, 48_u64 + (*n % 10_u64));
        set len = *len + 1u;
        set n = *n / 10_u64;
    }
    let out_digits = @var_uninit([20u]u8);
    let i = @var(0u);
    while (*i < *len) {
        set out_digits[*i] = *(rev[*len - 1u - *i]);
        set i = *i + 1u;
    }
    return io::Writer::write(w, Slice$[u8]{ data = out_digits[0u], length = *len });
}

@internal
func fmt_i64_core(w: &io::Writer, value: i64, spec: String): Status$[Error] {
    if (value < 0_i64) {
        // Overflow-safe two's complement magnitude: handles i64::MIN accurately.
        let mag = (~@itoi(u64, value)) + 1_u64;
        return fmt_u64_core(w, true, mag, spec);
    }
    return fmt_u64_core(w, false, @itoi(u64, value), spec);
}

@internal
func pow10_f64(n: usize): f64 {
    let acc = @var(1.0_f64);
    let i = @var(0u);
    while (*i < n) {
        set acc = *acc * 10.0_f64;
        set i = *i + 1u;
    }
    return *acc;
}

@internal
func pow10_u64(n: usize): u64 {
    let acc = @var(1_u64);
    let i = @var(0u);
    while (*i < n) {
        set acc = *acc * 10_u64;
        set i = *i + 1u;
    }
    return *acc;
}

@internal
func fmt_float_core(w: &io::Writer, value: f64, default_sig: usize, max_fixed_exp: i32, spec: String): Status$[Error] {
    if (spec.length != 0u) {
        return Status$[Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    if (f64::is_nan(value)) {
        return io::Writer::write_string(w, "NaN");
    }
    let bits = @bitcast(u64, value);
    let neg = (bits >> 63u) != 0_u64;
    if (f64::is_infinite(value)) {
        if (neg) {
            return io::Writer::write_string(w, "-inf");
        }
        return io::Writer::write_string(w, "inf");
    }

    if (neg) {
        let st_neg = io::Writer::write_byte(w, 45_u8);
        if (Status$[Error]::is_err(st_neg)) { return st_neg; }
    }

    let abs_v = f64::abs(value);
    if (abs_v == 0.0_f64) {
        return io::Writer::write_byte(w, 48_u8);
    }

    // Normalize abs_v into [1.0, 10.0) and compute base-10 exponent exp10.
    let m = @var(abs_v);
    let exp10 = @var(0_i32);
    if (*m >= 1.0e256_f64) { set m = *m / 1.0e256_f64; set exp10 = *exp10 + 256_i32; }
    if (*m >= 1.0e128_f64) { set m = *m / 1.0e128_f64; set exp10 = *exp10 + 128_i32; }
    if (*m >= 1.0e64_f64)  { set m = *m / 1.0e64_f64;  set exp10 = *exp10 + 64_i32;  }
    if (*m >= 1.0e32_f64)  { set m = *m / 1.0e32_f64;  set exp10 = *exp10 + 32_i32;  }
    if (*m >= 1.0e16_f64)  { set m = *m / 1.0e16_f64;  set exp10 = *exp10 + 16_i32;  }
    if (*m >= 1.0e8_f64)   { set m = *m / 1.0e8_f64;   set exp10 = *exp10 + 8_i32;   }
    if (*m >= 1.0e4_f64)   { set m = *m / 1.0e4_f64;   set exp10 = *exp10 + 4_i32;   }
    if (*m >= 1.0e2_f64)   { set m = *m / 1.0e2_f64;   set exp10 = *exp10 + 2_i32;   }
    if (*m >= 1.0e1_f64)   { set m = *m / 1.0e1_f64;   set exp10 = *exp10 + 1_i32;   }

    if (*m < 1.0e-255_f64) { set m = *m * 1.0e256_f64; set exp10 = *exp10 - 256_i32; }
    if (*m < 1.0e-127_f64) { set m = *m * 1.0e128_f64; set exp10 = *exp10 - 128_i32; }
    if (*m < 1.0e-63_f64)  { set m = *m * 1.0e64_f64;  set exp10 = *exp10 - 64_i32;  }
    if (*m < 1.0e-31_f64)  { set m = *m * 1.0e32_f64;  set exp10 = *exp10 - 32_i32;  }
    if (*m < 1.0e-15_f64)  { set m = *m * 1.0e16_f64;  set exp10 = *exp10 - 16_i32;  }
    if (*m < 1.0e-7_f64)   { set m = *m * 1.0e8_f64;   set exp10 = *exp10 - 8_i32;   }
    if (*m < 1.0e-3_f64)   { set m = *m * 1.0e4_f64;   set exp10 = *exp10 - 4_i32;   }
    if (*m < 1.0e-1_f64)   { set m = *m * 1.0e2_f64;   set exp10 = *exp10 - 2_i32;   }
    if (*m < 1.0_f64)      { set m = *m * 1.0e1_f64;   set exp10 = *exp10 - 1_i32;   }
    if (*m >= 10.0_f64)    { set m = *m / 10.0_f64;    set exp10 = *exp10 + 1_i32;   }

    // Round mantissa to default_sig significant decimal digits.
    let scale_f = pow10_f64(default_sig - 1u);
    let rounded = @var(@ftoi(u64, *m * scale_f + 0.5_f64));
    let overflow_thresh = pow10_u64(default_sig);
    if (*rounded >= overflow_thresh) {
        set rounded = *rounded / 10_u64;
        set exp10 = *exp10 + 1_i32;
    }

    let digits = @var_uninit([18u]u8);
    let tmp = @var(*rounded);
    let k = @var(default_sig);
    while (*k > 0u) {
        set k = *k - 1u;
        set digits[*k] = @itoi(u8, 48_u64 + (*tmp % 10_u64));
        set tmp = *tmp / 10_u64;
    }

    let dlen = @var(default_sig);
    while (*dlen > 1u && *(digits[*dlen - 1u]) == 48_u8) {
        set dlen = *dlen - 1u;
    }

    if (*exp10 < -4_i32 || *exp10 >= max_fixed_exp) {
        let st_d0 = io::Writer::write_byte(w, *(digits[0u]));
        if (Status$[Error]::is_err(st_d0)) { return st_d0; }
        if (*dlen > 1u) {
            let st_dot = io::Writer::write_byte(w, 46_u8);
            if (Status$[Error]::is_err(st_dot)) { return st_dot; }
            let st_f = io::Writer::write(w, Slice$[u8]{ data = digits[1u], length = *dlen - 1u });
            if (Status$[Error]::is_err(st_f)) { return st_f; }
        }
        let st_e = io::Writer::write_byte(w, 101_u8); // 'e'
        if (Status$[Error]::is_err(st_e)) { return st_e; }
        return fmt_i64_core(w, @itoi(i64, *exp10), "");
    }

    if (*exp10 >= 0_i32) {
        let int_digits = @itoi(usize, *exp10) + 1u;
        if (int_digits >= *dlen) {
            let st_i1 = io::Writer::write(w, Slice$[u8]{ data = digits[0u], length = *dlen });
            if (Status$[Error]::is_err(st_i1)) { return st_i1; }
            if (int_digits > *dlen) {
                return fmt_write_repeat(w, 48_u8, int_digits - *dlen);
            }
            return Status$[Error]::Ok;
        }
        let st_i = io::Writer::write(w, Slice$[u8]{ data = digits[0u], length = int_digits });
        if (Status$[Error]::is_err(st_i)) { return st_i; }
        let st_dot = io::Writer::write_byte(w, 46_u8);
        if (Status$[Error]::is_err(st_dot)) { return st_dot; }
        return io::Writer::write(w, Slice$[u8]{ data = digits[int_digits], length = *dlen - int_digits });
    }

    // 1e-4 <= |x| < 1.0: "0." + leading zeros + significant digits
    let lead_zeros = @itoi(usize, -(*exp10) - 1_i32);
    let st_0d = io::Writer::write_string(w, "0.");
    if (Status$[Error]::is_err(st_0d)) { return st_0d; }
    if (lead_zeros > 0u) {
        let st_lz = fmt_write_repeat(w, 48_u8, lead_zeros);
        if (Status$[Error]::is_err(st_lz)) { return st_lz; }
    }
    return io::Writer::write(w, Slice$[u8]{ data = digits[0u], length = *dlen });
}

// =========================================================================
// Internal shared default parsing helpers (integers & IEEE 754 floats).
// Parse specifiers are reserved for future design; currently only "" is accepted.
// =========================================================================

@internal
func parse_u64_bounded(s: String, spec: String, max_val: u64): Result$[u64, Error] {
    if (spec.length != 0u) {
        return Result$[u64, Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    if (s.length == 0u) {
        return Result$[u64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
    }
    let idx = @var(0u);
    if (String::byte_at(s, 0u) == 43_u8) { // '+'
        set idx = 1u;
        if (*idx >= s.length) {
            return Result$[u64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
        }
    }
    let acc = @var(0_u64);
    while (*idx < s.length) {
        let ch = String::byte_at(s, *idx);
        if (ch < 48_u8 || ch > 57_u8) {
            return Result$[u64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
        }
        let digit = @itoi(u64, ch - 48_u8);
        if (*acc > (max_val - digit) / 10_u64) {
            return Result$[u64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
        }
        set acc = *acc * 10_u64 + digit;
        set idx = *idx + 1u;
    }
    return Result$[u64, Error]::Ok{ *acc };
}

@internal
func parse_i64_bounded(s: String, spec: String, max_pos: u64, max_neg_mag: u64): Result$[i64, Error] {
    if (spec.length != 0u) {
        return Result$[i64, Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    if (s.length == 0u) {
        return Result$[i64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
    }
    let idx = @var(0u);
    let neg = @var(false);
    let first = String::byte_at(s, 0u);
    if (first == 45_u8) { // '-'
        set neg = true;
        set idx = 1u;
    } else if (first == 43_u8) { // '+'
        set idx = 1u;
    }
    if (*idx >= s.length) {
        return Result$[i64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
    }
    let limit = @var(max_pos);
    if (*neg) {
        set limit = max_neg_mag;
    }
    let mag = @var(0_u64);
    while (*idx < s.length) {
        let ch = String::byte_at(s, *idx);
        if (ch < 48_u8 || ch > 57_u8) {
            return Result$[i64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
        }
        let digit = @itoi(u64, ch - 48_u8);
        if (*mag > (*limit - digit) / 10_u64) {
            return Result$[i64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
        }
        set mag = *mag * 10_u64 + digit;
        set idx = *idx + 1u;
    }
    if (*neg) {
        return Result$[i64, Error]::Ok{ @itoi(i64, (~(*mag)) + 1_u64) };
    }
    return Result$[i64, Error]::Ok{ @itoi(i64, *mag) };
}

@internal
func ascii_eq_ignore_case(a: String, b: String): bool {
    if (a.length != b.length) {
        return false;
    }
    let i = @var(0u);
    while (*i < a.length) {
        let ca = @var(String::byte_at(a, *i));
        let cb = @var(String::byte_at(b, *i));
        if (*ca >= 65_u8 && *ca <= 90_u8) { set ca = *ca + 32_u8; }
        if (*cb >= 65_u8 && *cb <= 90_u8) { set cb = *cb + 32_u8; }
        if (*ca != *cb) {
            return false;
        }
        set i = *i + 1u;
    }
    return true;
}

@internal
func parse_f64_core(s: String, spec: String): Result$[f64, Error] {
    if (spec.length != 0u) {
        return Result$[f64, Error]::Err{ Error::new(ErrorKind::InvalidFormat) };
    }
    if (s.length == 0u) {
        return Result$[f64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
    }
    let idx = @var(0u);
    let neg = @var(false);
    let first = String::byte_at(s, 0u);
    if (first == 45_u8) { // '-'
        set neg = true;
        set idx = 1u;
    } else if (first == 43_u8) { // '+'
        set idx = 1u;
    }
    if (*idx >= s.length) {
        return Result$[f64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
    }

    let rest = String::subslice(s, *idx, s.length - *idx);
    if (ascii_eq_ignore_case(rest, "nan")) {
        return Result$[f64, Error]::Ok{ f64::NAN };
    }
    if (ascii_eq_ignore_case(rest, "inf") || ascii_eq_ignore_case(rest, "infinity")) {
        if (*neg) {
            return Result$[f64, Error]::Ok{ f64::NEG_INF };
        }
        return Result$[f64, Error]::Ok{ f64::INF };
    }

    let mant = @var(0_u64);
    let sig_count = @var(0u);
    let saw_digit = @var(false);
    let dec_exp = @var(0_i32);
    let round_checked = @var(false);

    while (*idx < s.length) {
        let ch = String::byte_at(s, *idx);
        if (ch < 48_u8 || ch > 57_u8) {
            break;
        }
        set saw_digit = true;
        let d = @itoi(u64, ch - 48_u8);
        if (*sig_count == 0u && d == 0_u64) {
            // Skip leading zeros
        } else if (*sig_count < 19u) {
            set mant = *mant * 10_u64 + d;
            set sig_count = *sig_count + 1u;
        } else {
            if (!(*round_checked)) {
                set round_checked = true;
                if (d >= 5_u64 && *mant < u64::MAX) {
                    set mant = *mant + 1_u64;
                }
            }
            if (*dec_exp < 100000_i32) {
                set dec_exp = *dec_exp + 1_i32;
            }
        }
        set idx = *idx + 1u;
    }

    if (*idx < s.length && String::byte_at(s, *idx) == 46_u8) { // '.'
        set idx = *idx + 1u;
        while (*idx < s.length) {
            let ch = String::byte_at(s, *idx);
            if (ch < 48_u8 || ch > 57_u8) {
                break;
            }
            set saw_digit = true;
            let d = @itoi(u64, ch - 48_u8);
            if (*sig_count == 0u && d == 0_u64) {
                if (*dec_exp > -100000_i32) {
                    set dec_exp = *dec_exp - 1_i32;
                }
            } else if (*sig_count < 19u) {
                set mant = *mant * 10_u64 + d;
                set sig_count = *sig_count + 1u;
                if (*dec_exp > -100000_i32) {
                    set dec_exp = *dec_exp - 1_i32;
                }
            } else if (!(*round_checked)) {
                set round_checked = true;
                if (d >= 5_u64 && *mant < u64::MAX) {
                    set mant = *mant + 1_u64;
                }
            }
            set idx = *idx + 1u;
        }
    }

    if (!(*saw_digit)) {
        return Result$[f64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
    }

    let exp_part = @var(0_i32);
    if (*idx < s.length) {
        let e_ch = String::byte_at(s, *idx);
        if (e_ch == 101_u8 || e_ch == 69_u8) { // 'e' or 'E'
            set idx = *idx + 1u;
            let exp_neg = @var(false);
            if (*idx < s.length) {
                let sgn = String::byte_at(s, *idx);
                if (sgn == 45_u8) {
                    set exp_neg = true;
                    set idx = *idx + 1u;
                } else if (sgn == 43_u8) {
                    set idx = *idx + 1u;
                }
            }
            let saw_exp_digit = @var(false);
            let exp_mag = @var(0_i32);
            while (*idx < s.length) {
                let ch = String::byte_at(s, *idx);
                if (ch < 48_u8 || ch > 57_u8) {
                    break;
                }
                set saw_exp_digit = true;
                if (*exp_mag < 100000_i32) {
                    set exp_mag = *exp_mag * 10_i32 + @itoi(i32, ch - 48_u8);
                }
                set idx = *idx + 1u;
            }
            if (!(*saw_exp_digit)) {
                return Result$[f64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
            }
            if (*exp_neg) {
                set exp_part = -(*exp_mag);
            } else {
                set exp_part = *exp_mag;
            }
        }
    }

    if (*idx != s.length) {
        return Result$[f64, Error]::Err{ Error::new(ErrorKind::InvalidInput) };
    }

    if (*mant == 0_u64) {
        if (*neg) {
            return Result$[f64, Error]::Ok{ -0.0_f64 };
        }
        return Result$[f64, Error]::Ok{ 0.0_f64 };
    }

    let total_exp = *dec_exp + *exp_part;
    if (total_exp > 325_i32) {
        if (*neg) {
            return Result$[f64, Error]::Ok{ f64::NEG_INF };
        }
        return Result$[f64, Error]::Ok{ f64::INF };
    }
    if (total_exp < -350_i32) {
        if (*neg) {
            return Result$[f64, Error]::Ok{ -0.0_f64 };
        }
        return Result$[f64, Error]::Ok{ 0.0_f64 };
    }

    let val = @var(@itof(f64, *mant));
    if (total_exp > 0_i32) {
        if (total_exp <= 22_i32) {
            set val = *val * pow10_f64(@itoi(usize, total_exp));
        } else {
            let e = @var(total_exp);
            if (*e >= 256_i32) { set val = *val * 1.0e256_f64; set e = *e - 256_i32; }
            if (*e >= 128_i32) { set val = *val * 1.0e128_f64; set e = *e - 128_i32; }
            if (*e >= 64_i32)  { set val = *val * 1.0e64_f64;  set e = *e - 64_i32;  }
            if (*e >= 32_i32)  { set val = *val * 1.0e32_f64;  set e = *e - 32_i32;  }
            if (*e >= 16_i32)  { set val = *val * 1.0e16_f64;  set e = *e - 16_i32;  }
            if (*e >= 8_i32)   { set val = *val * 1.0e8_f64;   set e = *e - 8_i32;   }
            if (*e >= 4_i32)   { set val = *val * 1.0e4_f64;   set e = *e - 4_i32;   }
            if (*e >= 2_i32)   { set val = *val * 1.0e2_f64;   set e = *e - 2_i32;   }
            if (*e >= 1_i32)   { set val = *val * 1.0e1_f64;   set e = *e - 1_i32;   }
        }
    } else if (total_exp < 0_i32) {
        let abs_e = -total_exp;
        if (abs_e <= 22_i32) {
            set val = *val / pow10_f64(@itoi(usize, abs_e));
        } else {
            let e = @var(abs_e);
            if (*e >= 256_i32) { set val = *val / 1.0e256_f64; set e = *e - 256_i32; }
            if (*e >= 128_i32) { set val = *val / 1.0e128_f64; set e = *e - 128_i32; }
            if (*e >= 64_i32)  { set val = *val / 1.0e64_f64;  set e = *e - 64_i32;  }
            if (*e >= 32_i32)  { set val = *val / 1.0e32_f64;  set e = *e - 32_i32;  }
            if (*e >= 16_i32)  { set val = *val / 1.0e16_f64;  set e = *e - 16_i32;  }
            if (*e >= 8_i32)   { set val = *val / 1.0e8_f64;   set e = *e - 8_i32;   }
            if (*e >= 4_i32)   { set val = *val / 1.0e4_f64;   set e = *e - 4_i32;   }
            if (*e >= 2_i32)   { set val = *val / 1.0e2_f64;   set e = *e - 2_i32;   }
            if (*e >= 1_i32)   { set val = *val / 1.0e1_f64;   set e = *e - 1_i32;   }
        }
    }

    if (*neg) {
        return Result$[f64, Error]::Ok{ -(*val) };
    }
    return Result$[f64, Error]::Ok{ *val };
}
