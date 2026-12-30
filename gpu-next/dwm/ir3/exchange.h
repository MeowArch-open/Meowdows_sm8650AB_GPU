#pragma once
#include "../program.h"
#include "compile.h"
namespace zorn::desktop::broker {
constexpr U protocol = 0x5249335a, revision = 1;
constexpr U requestWords = 14 * 1024, outputWords = 8192;
struct Identity {
    U magic, version, requestBytes, replyBytes;
};
struct Poll {
    Identity protocol;
    Fence pending;
};
struct Work {
    Identity protocol;
    Fence ticket;
    Source source;
    U tokens[requestWords];
};
struct Product {
    a750_layout state;
    binary_info info;
    U code[outputWords];
};
struct Answer {
    Identity protocol;
    Fence ticket;
    U success, reserved;
    Product stage;
};
constexpr Identity identity{protocol, revision, sizeof(Work), sizeof(Answer)};
constexpr bool correct(const Identity &a) {
    return a.magic == protocol && a.version == revision && a.requestBytes == sizeof(Work) &&
           a.replyBytes == sizeof(Answer);
}
static_assert(sizeof(Work) < 65536 && sizeof(Answer) < 65536 && sizeof(Product) == 33208);
} // namespace zorn::desktop::broker
