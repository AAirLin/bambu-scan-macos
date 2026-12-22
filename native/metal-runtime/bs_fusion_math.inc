// Replacements for the three long loops in the pinned binary64 emulation.
// Estimate one radix-2^18 digit in FP32, then correct in *integer* arithmetic.
// The estimate is never used for rounding the answer. Keep unpack, exceptional
// cases and round-to-nearest-even (including subnormals) in the translator.
static bool bs_fusion_math(std::string &s) {
    auto replace=[&](const char *first, const char *after, const char *msl) {
        size_t a=s.find(first);
        if (a==std::string::npos) return false;
        size_t b=s.find(after,a);
        if (b==std::string::npos) return false;
        s.replace(a,b-a,msl);
        return true;
    };
    if (!replace("    while (sig >= (1ul << 56))", "    if (exp <= 0)",R"MSL(
    int dist = int(clz(sig)) - 8;
    if (dist < 0) {
        int n = -dist;
        sig = (sig >> n) | ulong((sig & ((1ul << n)-1ul)) != 0ul);
        exp += n;
    } else if (dist > 0 && exp > 1) {
        int n = min(dist,exp-1);
        sig <<= n;
        exp -= n;
    }
)MSL")) return false;
    if (!replace("    // Restoring binary division for 56 quotient bits", "    return _f64_pack_round_rne(sign, exp, q);", R"MSL(
    // 1 <= rem/div < 2. Remove the leading one. Normalized div has 53 bits;
    // converting its high 32 bits loses < 2^-31 before FP32 rounding. Even
    // a few ulps of estimate error at 2^18 are < 1 digit. The exact residual
    // fits in signed 55 bits so the modulo 2^64 products below are sufficient.
    rem -= div;
    ulong q = 1ul;
    float scale = 262144.0f / float(uint(div >> 21));
    #pragma unroll
    for (int i=0; i<3; ++i) {
        uint digit = uint(float(uint(rem >> 21)) * scale);
        rem = (rem << 18) - ulong(digit)*div;
        if (rem >> 63) { --digit; rem += div; }
        else if (rem >= div) { ++digit; rem -= div; }
        q = (q << 18) | ulong(digit);
    }
    q = (q << 1) | ulong(rem != 0ul);
)MSL")) return false;
    return replace("    // Shift rem_lo left so bit 52", "    return _f64_pack_round_rne(0ul, exp, q);", R"MSL(
    // Root of a 53/54-bit radicand m. Start with the top 38 bits and a
    // 19-bit root. Correct the estimated root using the difference of
    // consecutive squares; then consume two groups of 36 bits (16 + 56 zeroes).
    ulong m = rem_lo;
    ulong q = ulong(uint(sqrt(float(uint(m >> 22))*64.0f)));
    ulong r = (m >> 16) - q*q;
    if (r >> 63) { --q; r += 2ul*q+1ul; }
    else if (r >= 2ul*q+1ul) { r -= 2ul*q+1ul; ++q; }
    #pragma unroll
    for (int i=0; i<2; ++i) {
        ulong x = (r << 36) | (i==0 ? (m & 65535ul) << 20 : 0ul);
        // Linearize (q*B + d)^2. The omitted d^2 changes the estimate by
        // < 0.5 digit since q >= B = 2^18. Retain 30+ bits for the estimate.
        uint d = i==0 ? uint((float(uint(r))*131072.0f + float(uint(m & 65535ul))*2.0f) / float(uint(q)))
                       : uint(float(uint(r >> 6))*131072.0f / float(uint(q >> 6)));
        r = x - ((q << 19)+ulong(d))*ulong(d);
        q = (q << 18) + ulong(d);
        // Residual after an estimate is < 2^58. High bits of x and the
        // product cancel; unsigned wraparound here is intentional.
        if (r >> 63) { --q; r += 2ul*q+1ul; }
        else if (r >= 2ul*q+1ul) { r -= 2ul*q+1ul; ++q; }
    }
    q = (q << 1) | ulong(r != 0ul);
)MSL");
}
