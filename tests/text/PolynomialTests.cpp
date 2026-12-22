#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "text/Polynomial.h"

#include <algorithm>
#include <vector>

using namespace osmium::text;

namespace {

std::vector<double> sorted(const double* roots, int count)
{
    std::vector<double> result(roots, roots + count);
    std::sort(result.begin(), result.end());
    return result;
}

} // namespace

TEST_CASE("cubic with three real roots")
{
    double roots[3];
    // (x - 1)(x - 2)(x - 3) = x³ - 6x² + 11x - 6
    int count = solveCubic(roots, 1, -6, 11, -6);
    REQUIRE(count == 3);
    std::vector<double> r = sorted(roots, count);
    CHECK(r[0] == doctest::Approx(1.0));
    CHECK(r[1] == doctest::Approx(2.0));
    CHECK(r[2] == doctest::Approx(3.0));

    // x³ - x = x(x - 1)(x + 1), scaled by 4.
    count = solveCubic(roots, 4, 0, -4, 0);
    REQUIRE(count == 3);
    r = sorted(roots, count);
    CHECK(r[0] == doctest::Approx(-1.0));
    CHECK(r[1] == doctest::Approx(0.0));
    CHECK(r[2] == doctest::Approx(1.0));
}

TEST_CASE("cubic with one real root")
{
    double roots[3];
    // (x - 2)(x² + 1) = x³ - 2x² + x - 2
    int count = solveCubic(roots, 1, -2, 1, -2);
    REQUIRE(count == 1);
    CHECK(roots[0] == doctest::Approx(2.0));
}

TEST_CASE("cubic with a negligible leading coefficient falls back to the quadratic")
{
    double roots[3];
    // 2(x - 1)(x - 4) = 2x² - 10x + 8
    int count = solveCubic(roots, 0, 2, -10, 8);
    REQUIRE(count == 2);
    std::vector<double> r = sorted(roots, count);
    CHECK(r[0] == doctest::Approx(1.0));
    CHECK(r[1] == doctest::Approx(4.0));
}

TEST_CASE("quadratic edge cases")
{
    double roots[2];
    CHECK(solveQuadratic(roots, 1, 0, 1) == 0); // x² + 1: no real roots
    REQUIRE(solveQuadratic(roots, 0, 2, -6) == 1);
    CHECK(roots[0] == doctest::Approx(3.0)); // linear: 2x - 6
    CHECK(solveQuadratic(roots, 0, 0, 5) == 0);
    REQUIRE(solveQuadratic(roots, 1, -4, 4) == 1); // (x - 2)²
    CHECK(roots[0] == doctest::Approx(2.0));
}
