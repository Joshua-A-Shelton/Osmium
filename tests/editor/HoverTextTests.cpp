#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/HoverText.h"

using namespace osmium::editor;

TEST_CASE("hover text: a function of clangd's")
{
    HoverText text = readHoverText("### function `add`\n\n---\n→ `int`\n\nParameters:\n\n- `int a`\n- `int b`\n\n"
                                   "Adds two numbers.  \n@param a the `first` \\_one\\_\n\n- a list\n\n---\n"
                                   "```cpp\nint add(int a,\n        int b)\n```");
    CHECK(text.declaration == "int add(int a,\n        int b)");
    CHECK(text.more.empty());
    CHECK(text.comment == "Adds two numbers.\n@param a the first _one_\n\n- a list");
}

TEST_CASE("hover text: a value, and a type only if the declaration has auto")
{
    HoverText constant = readHoverText("### variable `most`\n\n---\nType: `const int`\n\nValue = `32 (0x20)`\n\n"
                                       "Passed as b\n\nHow many.\n\n---\n```cpp\nconstexpr int most = 0x20\n```");
    CHECK(constant.more == "Value = 32 (0x20)");
    CHECK(constant.comment == "How many.");
    HoverText deduced = readHoverText("### variable `k`\n\n---\nType: `int`\n\nValue = `3`\n\n---\n```cpp\n"
                                      "// In main\nauto k = add(1, 2)\n```");
    CHECK(deduced.more == "Type: int   Value = 3");
    CHECK(deduced.declaration == "// In main\nauto k = add(1, 2)");
    CHECK(deduced.comment.empty());
    CHECK(readHoverText("### variable `automatic`\n\n---\nType: `int`\n\n---\n```cpp\nint automatic\n```").more.empty());
}

TEST_CASE("hover text: other servers', and none")
{
    HoverText text = readHoverText("```csharp\r\nvoid Go()\r\n```\r\nType: this is said.\n```\nGo();\n```");
    CHECK(text.declaration == "void Go()");
    CHECK(text.comment == "Type: this is said.\nGo();");
    CHECK(readHoverText("Only text").comment == "Only text");
    CHECK(readHoverText("").isEmpty());
    CHECK(readHoverText("### x\n---").isEmpty());
}
