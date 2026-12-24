#pragma once
#include <cstddef>
namespace GL { namespace MapSelectData {
struct Dest { const char* Id; const char* Title; const char* Location; const char* ScenePath; const char* CodeHint; const char* EntranceId; const char* PresetId; };
inline constexpr Dest kDests[] = {
  {"00000000-0000-0000-0000-000000000200", "UI_CONTRACT_PEACOCK_TITLE", "LOCATION_PARIS", "assembly:/_PRO/Scenes/Missions/Paris/_Scene_FashionShowHit_01.entity", "Peacock", "74062d4a-3386-44b8-83e0-1d0348e5976f", "166eac24-71b1-5dcc-9f64-59f0c2666c7b"},
  {"00000000-0000-0000-0000-000000000600", "UI_CONTRACT_OCTOPUS_TITLE", "LOCATION_COASTALTOWN", "assembly:/_PRO/Scenes/Missions/CoastalTown/Mission01.entity", "Octopus", "249659f3-8989-4ffc-b727-4902e954605f", "f3f51312-e3cc-5470-b92d-8f1bd9457f46"},
  {"00000000-0000-0000-0000-000000000400", "UI_CONTRACT_SPIDER_TITLE", "LOCATION_MARRAKECH", "assembly:/_PRO/Scenes/Missions/Marrakesh/_Scene_Mission_Spider.entity", "Spider", "52598840-4d4d-46de-9446-5f9c64760105", "6cef9a7a-539e-5012-b311-aed9e60a1b47"},
  {"db341d9f-58a4-411d-be57-0bc4ed85646b", "UI_CONTRACT_TIGER_TITLE", "LOCATION_BANGKOK", "assembly:/_PRO/Scenes/Missions/Bangkok/_Scene_Mission_Tiger.entity", "Tiger", "3aa4388f-6f87-44a4-b3dc-ac015bf65264", "35b91a0e-4409-5408-801e-5111755f3b38"},
  {"42bac555-bbb9-429d-a8ce-f1ffdf94211c", "UI_CONTRACT_BULL_TITLE", "LOCATION_COLORADO", "assembly:/_PRO/Scenes/Missions/Colorado_2/_scene_mission_bull.entity", "Bull", "e5c0d1a4-72b0-4cc0-857d-8bb155ea09f4", "dc0bb93b-2448-5342-a0dd-1d4e13f4ef49"},
  {"0e81a82e-b409-41e9-9e3b-5f82e57f7a12", "UI_CONTRACT_SNOW_CRANE_TITLE", "LOCATION_HOKKAIDO", "assembly:/_PRO/Scenes/Missions/Hokkaido/_Scene_Mission_SnowCrane.entity", "SnowCrane", "85ef518f-0e94-4e5e-9fd2-66fb84d2d0bb", "9b751d7f-73e6-5389-be52-434dff06d69f"},
  {"c65019e5-43a8-4a33-8a2a-84c750a5eeb3", "UI_CONTRACT_SHEEP_TITLE", "LOCATION_NEWZEALAND", "assembly:/_pro/scenes/missions/sheep/scene_sheep.entity", "Sheep", "78477425-7330-4092-ad71-6548e07ccc93", "96328cc5-4549-5cef-9e6d-c15a7a92343c"},
  {"c1d015b4-be08-4e44-808e-ada0f387656f", "UI_CONTRACT_FLAMINGO_TITLE", "LOCATION_MIAMI", "assembly:/_pro/scenes/missions/miami/scene_flamingo.entity", "Flamingo", "3e84bc0c-c1a9-4bec-90bf-cfbdb9818ec7", "f2a6fa4d-54d6-5768-84b3-4e1f96be0acd"},
  {"422519be-ed2e-44df-9dac-18f739d44fd9", "UI_CONTRACT_HIPPO_TITLE", "LOCATION_COLOMBIA", "assembly:/_pro/scenes/missions/colombia/scene_hippo.entity", "Hippo", "4b344092-e910-4c2f-80c8-9f2501e411bb", "77f5c147-f167-5c71-b611-1ba537d239b0"},
  {"0fad48d7-3d0f-4c66-8605-6cbe9c3a46d7", "UI_CONTRACT_MONGOOSE_TITLE", "LOCATION_MUMBAI", "assembly:/_pro/scenes/missions/Mumbai/scene_mongoose.entity", "Mongoose", "c7596e36-43ae-4e03-aa66-84f6a88f0cd3", "d452cf29-1508-5d6e-9951-985f5bdf2299"},
  {"82f55837-e26c-41bf-bc6e-fa97b7981fbc", "UI_CONTRACT_SKUNK_TITLE", "LOCATION_NORTHAMERICA", "assembly:/_pro/scenes/missions/skunk/scene_skunk.entity", "Skunk", "896cf183-d974-4d45-a819-2f04466d95e2", "a397057c-d97f-5c56-8bf4-203b35ba08c6"},
  {"b2aac100-dfc7-4f85-b9cd-528114436f6c", "UI_CONTRACT_DUGONG_TITLE", "LOCATION_ROCKY_DUGONG", "assembly:/_pro/scenes/missions/Rocky/scene_dugong.entity", "Dugong", "a0b501e9-e693-4a67-9e95-8887855cc5c2", "c8aa679b-d03f-5e4f-a539-fed514fbf01a"},
  {"0d225edf-40cd-4f20-a30f-b62a373801d3", "UI_CONTRACT_MAGPIE_TITLE", "LOCATION_NORTHSEA", "assembly:/_pro/scenes/missions/theark/scene_magpie.entity", "Magpie", "0df05e9f-78ef-4ce7-b627-b9d1ad55f607", "76ad3fd4-3975-5fd9-998c-54bd2216979e"},
  {"7a03a97d-238c-48bd-bda0-e5f279569cce", "UI_CONTRACT_RACCOON_TITLE", "LOCATION_GREEDY_RACCOON", "assembly:/_pro/scenes/missions/Greedy/mission_raccoon/scene_raccoon_basic.entity", "Raccoon", "8df094e1-e4c9-4673-9341-f18594b31fa7", "b36a4e87-fd60-565a-8000-a12f2164130f"},
  {"095261b5-e15b-4ca1-9bb7-001fb85c5aaa", "UI_CONTRACT_STINGRAY_TITLE", "LOCATION_OPULENT_STINGRAY", "assembly:/_pro/scenes/missions/opulent/mission_stingray/scene_stingray_basic.entity", "Stingray", "7c0ea7df-ea2b-4b10-8398-5f2667dd7c40", "90124e7a-cd67-5612-8f2b-a372f85cc14a"},
  {"7d85f2b0-80ca-49be-a2b7-d56f67faf252", "UI_CONTRACT_GECKO_TITLE", "LOCATION_GOLDEN_GECKO", "assembly:/_pro/scenes/missions/golden/mission_gecko/scene_gecko_basic.entity", "Gecko", "bc531204-8e82-4550-b2a7-829b047dc6cc", "2948fa75-5247-5f1a-a699-de448b1ef87f"},
  {"755984a8-fb0b-4673-8637-95cfe7d34e0f", "UI_CONTRACT_BULLDOG_TITLE", "LOCATION_ANCESTRAL_BULLDOG", "assembly:/_PRO/Scenes/Missions/Ancestral/scene_bulldog.entity", "Bulldog", "9c111405-637e-46b7-a051-279039c533ab", "37b76586-7686-5047-af30-e87f03dd1abc"},
  {"ebcd14b2-0786-4ceb-a2a4-e771f60d0125", "UI_CONTRACT_FOX_MAIN_TITLE", "LOCATION_EDGY_FOX", "assembly:/_pro/scenes/missions/edgy/mission_fox/scene_fox_basic.entity", "Fox", "b4c9da30-44f2-447f-b64f-a8fbaa59b35d", "08f97f1e-b5b8-5a04-abbc-1d2ab4025c3d"},
  {"3d0cbb8c-2a80-442a-896b-fea00e98768c", "UI_CONTRACT_RAT_TITLE", "LOCATION_WET_RAT", "assembly:/_pro/scenes/missions/wet/scene_rat_basic.entity", "Rat", "d497ce5a-011e-4b40-9d69-341cc8141120", "735ffa70-efa7-5dbc-b652-f76e9c4bb7dc"},
  {"d42f850f-ca55-4fc9-9766-8c6a2b5c3129", "UI_CONTRACT_LLAMA_TITLE", "LOCATION_ELEGANT_LLAMA", "assembly:/_pro/scenes/missions/elegant/scene_llama.entity", "Llama", "930f79a4-48f5-4521-ae7b-78104d11fe30", "778c07a2-3978-5dac-9540-5520a6cede76"},
  {"a3e19d55-64a6-4282-bb3c-d18c3f3e6e29", "UI_CONTRACT_WOLVERINE_TITLE", "LOCATION_TRAPPED_WOLVERINE", "assembly:/_PRO/Scenes/Missions/trapped/scene_wolverine.entity", "Wolverine", "52464982-e7de-4f69-b60d-e8de2a8b1621", "f2ec5ee8-076f-5211-b035-beaa297ec295"},
};
inline constexpr size_t kDestCount = sizeof(kDests)/sizeof(kDests[0]);
inline constexpr const char* kRandomPresetId = "0b59e49f-1aa7-510e-849b-f608218e797c";
}}
