#include "Transport.h"

namespace GL {
std::unique_ptr<ITransport> CreateSteamSocketsTransport() { return nullptr; }
}
