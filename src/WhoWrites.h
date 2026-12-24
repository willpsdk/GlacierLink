#pragma once
#include <cstdint>
namespace GL {
bool WhoWrites(const void* address, uint32_t forMs, const char* what);
}
