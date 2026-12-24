#pragma once
#include <cstdint>
#include <string>
namespace GL {
namespace Address {
extern volatile long g_State;
uint32_t Look(uint32_t a);
struct Result { bool known = false, readable = false; int wanted = 0, found = 0, missing = 0, conflicts = 0, disordered = 0; uint32_t stamp = 0, size = 0; std::string text; };
Result Check(const wchar_t* exe);
const Result& Own();
std::string Lobby(const wchar_t* exe);
uint32_t Place(uint32_t a);
}
inline uint32_t Rva(uint32_t a) { return Address::g_State == 1 ? a : Address::Look(a); }
inline bool ExeKnown() { if (!Address::g_State) Address::Look(0); return Address::g_State == 1; }
}
inline uint32_t operator""_rva(unsigned long long a) { return GL::Rva((uint32_t)a); }
