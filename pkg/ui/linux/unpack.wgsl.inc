// Shadow the built-in only on adapters where the native unpack fails validation.
// Rebase normal binary16 exponents into binary32. Subnormals are multiples of
// 2^-24. Preserve the sign bit (including negative zero) and Inf/NaN payloads.
fn decode_half(h: u32) -> f32 {
    let sign = (h & 0x8000u) << 16u;
    let exponent = (h >> 10u) & 31u;
    let fraction = h & 1023u;
    if (exponent == 0u) {
        let small = f32(fraction) * 0x1p-24f;
        return bitcast<f32>(sign | bitcast<u32>(small));
    }
    let biased = select(exponent + 112u, 255u, exponent == 31u);
    return bitcast<f32>(sign | (biased << 23u) | (fraction << 13u));
}

fn unpack2x16float(bits: u32) -> vec2<f32> {
    return vec2<f32>(decode_half(bits), decode_half(bits >> 16u));
}
