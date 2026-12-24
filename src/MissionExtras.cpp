#include "MissionExtras.h"
#include "FileLog.h"

namespace GL {
static MissionExtras g_Ex;
MissionExtras& Extras() { return g_Ex; }

void MissionExtras::Init() { FileLog("[GL-MX] mission pin entity map ready"); }
void MissionExtras::OnClearScene() { std::lock_guard l(m_Mx); m_ByKey.clear(); }
void MissionExtras::NoteEntity(uint64_t key, ZEntityRef e) {
    if (!key || !e) return;
    std::lock_guard l(m_Mx); m_ByKey[key] = e;
}
bool MissionExtras::ResolveEntity(uint64_t key, ZEntityRef& out) {
    std::lock_guard l(m_Mx);
    auto it = m_ByKey.find(key);
    if (it == m_ByKey.end() || !it->second) return false;
    out = it->second; return true;
}
}
