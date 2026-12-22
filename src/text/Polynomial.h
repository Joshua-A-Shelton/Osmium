#pragma once

// Real roots of quadratic and cubic polynomials. The MSDF generator needs
// them to find the point on a quadratic curve nearest to a pixel.

namespace osmium::text {

// Roots of a*x² + b*x + c = 0, written to `roots`. Returns how many there
// are (0 to 2). Falls back to the linear equation when a is (near) zero;
// returns 0 when every coefficient is zero (every x is a root).
int solveQuadratic(double roots[2], double a, double b, double c);

// Real roots of a*x³ + b*x² + c*x + d = 0 (0 to 3), falling back to the
// quadratic when a is negligible compared with b.
int solveCubic(double roots[3], double a, double b, double c, double d);

} // namespace osmium::text
