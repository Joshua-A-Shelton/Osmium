#include "text/Polynomial.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace osmium::text {

namespace {

// When |b / a| is larger than this, a is treated as zero: the equation is
// really one degree lower, and dividing by a would only amplify rounding.
constexpr double negligibleRatio = 1e12;

// Roots of x³ + a*x² + b*x + c = 0 (leading coefficient 1).
//
// Substituting x = y - a/3 removes the x² term, leaving y³ + p*y + q = 0
// (here written with Q = -p/3 and R = q/2). Then:
// - if R² < Q³ there are three real roots, found with cosines (the
//   "trigonometric method": Cardano's formula would need complex numbers);
// - otherwise there is one real root (or a repeated one), from Cardano's
//   formula with real cube roots.
int solveCubicNormalized(double roots[3], double a, double b, double c)
{
    double a2 = a * a;
    double q = (a2 - 3.0 * b) / 9.0;
    double r = (a * (2.0 * a2 - 9.0 * b) + 27.0 * c) / 54.0;
    double r2 = r * r;
    double q3 = q * q * q;
    double shift = a / 3.0;
    if (r2 < q3)
    {
        double theta = std::acos(std::clamp(r / std::sqrt(q3), -1.0, 1.0));
        double m = -2.0 * std::sqrt(q);
        constexpr double third = 2.0 * std::numbers::pi / 3.0;
        roots[0] = m * std::cos(theta / 3.0) - shift;
        roots[1] = m * std::cos(theta / 3.0 + third) - shift;
        roots[2] = m * std::cos(theta / 3.0 - third) - shift;
        return 3;
    }
    double big = -std::cbrt(std::abs(r) + std::sqrt(r2 - q3));
    if (r < 0.0)
    {
        big = -big;
    }
    double small = big == 0.0 ? 0.0 : q / big;
    roots[0] = (big + small) - shift;
    // The other two roots are -(big + small)/2 - shift ± i*(√3/2)(big - small):
    // real (and equal) only when big == small.
    if (std::abs(big - small) <= 1e-12 * std::max(1.0, std::abs(big)))
    {
        roots[1] = -0.5 * (big + small) - shift;
        return 2;
    }
    return 1;
}

} // namespace

int solveQuadratic(double roots[2], double a, double b, double c)
{
    if (a == 0.0 || std::abs(b / a) > negligibleRatio)
    {
        if (b == 0.0)
        {
            return 0; // no roots, or (if c is 0 too) every x: neither is useful
        }
        roots[0] = -c / b;
        return 1;
    }
    double discriminant = b * b - 4.0 * a * c;
    if (discriminant < 0.0)
    {
        return 0;
    }
    if (discriminant == 0.0)
    {
        roots[0] = -b / (2.0 * a);
        return 1;
    }
    double root = std::sqrt(discriminant);
    roots[0] = (-b + root) / (2.0 * a);
    roots[1] = (-b - root) / (2.0 * a);
    return 2;
}

int solveCubic(double roots[3], double a, double b, double c, double d)
{
    if (a != 0.0)
    {
        double bn = b / a;
        if (std::abs(bn) < negligibleRatio)
        {
            return solveCubicNormalized(roots, bn, c / a, d / a);
        }
    }
    return solveQuadratic(roots, b, c, d);
}

} // namespace osmium::text
