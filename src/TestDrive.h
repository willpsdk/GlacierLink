#pragma once
#include <cstdint>
#include <string>
namespace GL {
struct TestState { const char* scene = ""; const char* gate = nullptr; bool coop = false, linked = false, havePeer = false; float peer[3] = {}; uint32_t run = 0; std::string room; };
bool TestDriveInstall(int instance);
bool TestDriveOn();
void TestDriveTick(const TestState& s);
std::string TestDriveCode();
}
