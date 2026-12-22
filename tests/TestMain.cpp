// doctest's main(): runs every TEST_CASE linked into osmium_tests.
// Osmium builds without exceptions, so doctest is told not to use them.
#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>
