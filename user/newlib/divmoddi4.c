/* GCC's signed 64-bit division helper for the i686 user build.
 * The installed MinGW compiler emits i686 objects but ships x86-64 libgcc.
 */
typedef unsigned long long Unsigned;

long long __divmoddi4(long long dividend, long long divisor, long long *remainder)
{
    Unsigned bits = dividend < 0 ? 0u - (Unsigned)dividend : (Unsigned)dividend;
    Unsigned denominator = divisor < 0 ? 0u - (Unsigned)divisor : (Unsigned)divisor;
    Unsigned quotient = 0, rest = 0;
    if (!denominator)
        __builtin_trap();

    /* Shift in one dividend bit at a time. The previous remainder is
       smaller than the divisor's magnitude, which is at most 2^63. */
    for (unsigned i = 0; i < 64; ++i) {
        rest = (rest << 1) | (bits >> 63);
        bits <<= 1;
        quotient <<= 1;
        if (rest >= denominator) {
            rest -= denominator;
            quotient |= 1;
        }
    }
    *remainder = (long long)(dividend < 0 ? 0u - rest : rest);
    return (long long)((dividend < 0) != (divisor < 0) ? 0u - quotient : quotient);
}
