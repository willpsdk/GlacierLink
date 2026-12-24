#pragma once
#include <string>
namespace GL::SaveFolder {
constexpr int kSlots = 59;
constexpr const char* kInterface = "STEAMREMOTESTORAGE_INTERFACE_VERSION016";
struct Slot { int index; void* fn; };
void Open(const std::wstring& folder);
bool On();
const Slot* Replacements(int& n);
void Original(void* const* table);
}
