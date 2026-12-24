#pragma once
#include <cstddef>
namespace GL { namespace MapSelectData {
struct DestBrick { const char* Id; const char* Brick; };
inline constexpr DestBrick kDestBricks[] = {
  {"b2aac100-dfc7-4f85-b9cd-528114436f6c", "assembly:/_PRO/scenes/missions/Rocky/mission_dugong.brick"},
  {"ebcd14b2-0786-4ceb-a2a4-e771f60d0125", "assembly:/_pro/scenes/missions/edgy/mission_fox/mission_fox.brick"},
  {"a3e19d55-64a6-4282-bb3c-d18c3f3e6e29", "assembly:/_pro/scenes/missions/trapped/mission_wolverine.brick"},
  {"3d0cbb8c-2a80-442a-896b-fea00e98768c", "assembly:/_pro/scenes/missions/wet/mission_rat.brick"},
  {"755984a8-fb0b-4673-8637-95cfe7d34e0f", "assembly:/_pro/scenes/missions/ancestral/mission_bulldog.brick"},
  {"7d85f2b0-80ca-49be-a2b7-d56f67faf252", "assembly:/_PRO/scenes/missions/golden/mission_gecko/mission_gecko.brick"},
  {"095261b5-e15b-4ca1-9bb7-001fb85c5aaa", "assembly:/_pro/scenes/missions/opulent/mission_stingray/mission_stingray.brick"},
  {"c65019e5-43a8-4a33-8a2a-84c750a5eeb3", "assembly:/_PRO/scenes/missions/sheep/mission_sheep.brick"},
  {"d42f850f-ca55-4fc9-9766-8c6a2b5c3129", "assembly:/_PRO/scenes/missions/elegant/mission_llama.brick"},
  {"c1d015b4-be08-4e44-808e-ada0f387656f", "assembly:/_PRO/scenes/missions/miami/mission_flamingo.brick"},
  {"0fad48d7-3d0f-4c66-8605-6cbe9c3a46d7", "assembly:/_PRO/scenes/missions/mumbai/mission_mongoose.brick"},
  {"7a03a97d-238c-48bd-bda0-e5f279569cce", "assembly:/_pro/scenes/missions/Greedy/mission_raccoon/mission_raccoon.brick"},
  {"422519be-ed2e-44df-9dac-18f739d44fd9", "assembly:/_PRO/scenes/missions/Colombia/mission_hippo.brick"},
  {"0d225edf-40cd-4f20-a30f-b62a373801d3", "assembly:/_PRO/scenes/missions/theark/mission_magpie.brick"},
  {"82f55837-e26c-41bf-bc6e-fa97b7981fbc", "assembly:/_PRO/scenes/missions/skunk/mission_skunk.brick"},
};
inline constexpr size_t kDestBrickCount = sizeof(kDestBricks)/sizeof(kDestBricks[0]);
}}
