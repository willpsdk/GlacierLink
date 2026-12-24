#pragma once
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include "Glacier/ZEntity.h"

namespace GL {

class MissionExtras {
public:
    void Init();
    void OnClearScene();
    void NoteEntity(uint64_t key, ZEntityRef e);
    bool ResolveEntity(uint64_t key, ZEntityRef& out);

private:
    std::recursive_mutex m_Mx;
    std::unordered_map<uint64_t, ZEntityRef> m_ByKey;
};

MissionExtras& Extras();

}
