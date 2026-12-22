#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/Ref.h"

namespace {

int destroyed = 0;

struct Counted : osmium::RefCounted
{
    int value = 0;
};

void destroyRefCounted(const Counted* object)
{
    ++destroyed;
    delete object;
}

} // namespace

TEST_CASE("Ref: copies share one object, freed with the last reference")
{
    destroyed = 0;
    {
        osmium::Ref<Counted> a(new Counted());
        CHECK(a->referenceCount() == 1);
        {
            osmium::Ref<Counted> b = a;
            CHECK(a->referenceCount() == 2);
            CHECK(b.get() == a.get());
            osmium::Ref<Counted> c = std::move(b);
            CHECK(a->referenceCount() == 2); // moved, not copied
            CHECK_FALSE(b);
        }
        CHECK(a->referenceCount() == 1);
        CHECK(destroyed == 0);
        a = osmium::Ref<Counted>(new Counted()); // the first one goes
        CHECK(destroyed == 1);
        osmium::Ref<const Counted> asConst = a; // to a const view
        CHECK(a->referenceCount() == 2);
    }
    CHECK(destroyed == 2);
}
