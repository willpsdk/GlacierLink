#pragma once
#include <cstdint>
#include <cstring>

namespace GL::Fuse {
struct Kind { uint64_t lo, hi; bool together; };
struct Id { uint64_t lo, hi; };
inline constexpr Kind kKinds[] = {
    { 0x4a83fe9e042fae7bull, 0xcab2714a915c7bacull, true },
    { 0x47e0aefba02af9a5ull, 0x7497c89ecc51679dull, true },
    { 0x494ec83d6b55c267ull, 0xf69b43814c5bdf85ull, true },
    { 0x4a727e81d7890635ull, 0x816d660b99652e82ull, true },
    { 0x438c8a8bbc9bf630ull, 0x955524e9d53d639bull, true },
    { 0x413f2e14e5b8b236ull, 0x3367a0ba11d392b8ull, true },
    { 0x499e02a6b988422aull, 0xd1e32b782a3096b7ull, true },
    { 0x40125345594b10dfull, 0x9a0cf09027fcaebeull, true },
    { 0x4000aa5aa49fe9f6ull, 0xb7b457ab0229ec8aull, true },
    { 0x4e3156f8093aa374ull, 0x3d0c45d3b1374aacull, true },
    { 0x469539085b427c22ull, 0x22fedcb01f45da80ull, true },
    { 0x4419b84f3f9cf03full, 0x5c77f9cf044731b8ull, false },
    { 0x4abec49b59e407dfull, 0x7ee426b00608bea1ull, false },
    { 0x484a6271d64f77a8ull, 0x61e40c7475ad5094ull, false },
    { 0x4014316c89957566ull, 0x0811c3df8b6ac288ull, false },
    { 0x4562119200d1f430ull, 0x75c5d0b638550fbeull, false },
    { 0x40889b90ba5cd3a3ull, 0xb5213b5fca255b9bull, false },
    { 0x49615d5f2ecc0ddeull, 0x05347d3dc6e776afull, false },
    { 0x493ff0c11a78f9c3ull, 0xab7e2b465b18c784ull, false },
    { 0x4f976109ec31f55full, 0xf666e6fa598f8692ull, false },
    { 0x4e6e73b4acaaf159ull, 0xb0fc6d8fa5c8759bull, false },
    { 0x4224fc4ec1434198ull, 0xb998cbecc01eef93ull, false },
    { 0x4076c6d7e5abe354ull, 0xf80b8df40ea2f6a2ull, false },
    { 0x48072f91f6878af9ull, 0x1d49470acced04acull, false },
};
inline constexpr Id kBlasts[] = {
    { 0x4006f5c621b3e0d9ull, 0x6990f37baf375e8dull }, { 0x400aeebc021ed731ull, 0xa69dafc56f8f5896ull },
    { 0x401f122a5dae5d54ull, 0x367331557374e1b9ull }, { 0x4044e42eee25fc91ull, 0x0d256d20c4b3b499ull },
    { 0x405717eef2c2ccd8ull, 0x0ffb321ffec28e8full }, { 0x40cc35708f1bae41ull, 0x6cf84a6acb7787beull },
    { 0x40d5812b71d7c7ebull, 0x01bff0599702b79bull }, { 0x412794cf2c5b9572ull, 0x99dba939f5aa9aadull },
    { 0x414e515c44654cf9ull, 0x11a15b9d64a1799full }, { 0x419955c03dd70135ull, 0x0b07aca10ed85bb5ull },
    { 0x41e1eb248bde9428ull, 0xd781dd825a9afd85ull }, { 0x41fa746de68927afull, 0x623216a02d40e283ull },
    { 0x422ef8fc3fc1a8f8ull, 0x371749a90c734a88ull }, { 0x423afc7fe7450009ull, 0xf54602207db3aba9ull },
    { 0x426cfd36ff72222full, 0xeee313c83c88f0b6ull }, { 0x427bae604ca96340ull, 0xd97fd66c299e11a0ull },
    { 0x4280e453b20fc045ull, 0x3672c1e5a0b0188bull }, { 0x42bd34e5c95c55aaull, 0x69b27839be3227bfull },
    { 0x42c05e2883149229ull, 0x4928df34e11276a3ull }, { 0x42cd3f3af04bd2e9ull, 0x672d955e84b75091ull },
    { 0x433886ef6561a437ull, 0x20be76345b001fa0ull }, { 0x4348dcd80bc37bb7ull, 0x16a47686fd2238a3ull },
    { 0x43a51c9a83a78b07ull, 0x6977537ed9352d80ull }, { 0x43ce89c667b6eb96ull, 0xf9552a096b527abaull },
    { 0x43ec3d9ca83349bfull, 0xc1abbe8cc9c8ee92ull }, { 0x43f8fa7c04812f8dull, 0xa9b2db87355f2190ull },
    { 0x444688cede55dbf0ull, 0xd167e34a6b285087ull }, { 0x4490e1dcc601c095ull, 0xc89add00e2e8aeaeull },
    { 0x4504dee95c0edabdull, 0x2a1c7a830dce8ea9ull }, { 0x451a83749cd12159ull, 0xc70bfe6070c23ab4ull },
    { 0x45393fa87488229bull, 0x68857965bfa7ba90ull }, { 0x4591ac707e8ba667ull, 0xb2cbea46d8c7de9bull },
    { 0x45c2f6de0209f0b7ull, 0x755ae3ab024830a7ull }, { 0x45fecaa68e77e2c5ull, 0xec6915c2756a9485ull },
    { 0x461da76e419bc68aull, 0x82a1259a7b3292baull }, { 0x463a8554765b2c7dull, 0x612182207bdee49eull },
    { 0x4641dd8d293af6ccull, 0xdef100fdcd1450b6ull }, { 0x4646ed6eb75010e8ull, 0x0d997a0aa37322baull },
    { 0x464f185a2699ad7aull, 0x6758fdd0587dc6b5ull }, { 0x46661534438b1b86ull, 0x18b323086ddc6fa7ull },
    { 0x467b06b76ebe5fc9ull, 0xbf45e5a4c24fa6b5ull }, { 0x46c8febec82fefa7ull, 0xb40ceffb45c9ec90ull },
    { 0x470d292d214d2ad9ull, 0xfa0e2ee7c9c4db8full }, { 0x47310c632b869559ull, 0x99df4e55964d4c84ull },
    { 0x473eff1a274a5798ull, 0xb598a7a5397f1392ull }, { 0x474501480a5bebc8ull, 0x6c11713c4bf5b290ull },
    { 0x474b2df1ae158afcull, 0x8dbb69ed581ec8abull }, { 0x47683bf1fc715a9aull, 0x5125b961ef0d67bdull },
    { 0x479fbbb1c01e5b78ull, 0x34024e32b2f8c188ull }, { 0x47a7c50a53284129ull, 0x263850b7a3cafa9eull },
    { 0x47ad0938689e578cull, 0x95f1a99ae8320596ull }, { 0x47d3fdb3356b016cull, 0xcfa8a5e673393c91ull },
    { 0x482f2eff038fc402ull, 0x4fb8cd9cb9f3e398ull }, { 0x483b94f79f63cd09ull, 0x31b3a0d6fe4fd993ull },
    { 0x48475176f591d4a3ull, 0xa324e9626fd849a1ull }, { 0x4864d64db128a36eull, 0xd82661615a32e397ull },
    { 0x48727096a185b8abull, 0xc4ed377138c0c58bull }, { 0x487b2cb7b124af9cull, 0x192247b9060a0fa9ull },
    { 0x488f892074a22451ull, 0xf3f9a06b24b53c88ull }, { 0x48bc3c9239ed33b4ull, 0x90783acc831c0fb6ull },
    { 0x48c55504095af579ull, 0x067a023c25ccd292ull }, { 0x48c639b1637a7b20ull, 0x62824828b68f0899ull },
    { 0x48fc74ce8ac6b59cull, 0x2c5f227f034f9083ull }, { 0x4954702fb6108af4ull, 0xc733084604127faeull },
    { 0x49796d531bfa04dbull, 0xbfe42559b4ee3a9eull }, { 0x49860964d2cddea0ull, 0x7ba53cb5566bd480ull },
    { 0x49911e776f935509ull, 0x3eab205c51d5a4baull }, { 0x49b2092dccdd6689ull, 0x6655e2026a41f885ull },
    { 0x49b7386f30fa1adeull, 0x1d6112d93ca2ddbdull }, { 0x49d52a119aabe1cfull, 0x3e2cf23eede8aa8bull },
    { 0x4a21c0728b7c3ec6ull, 0x52800251870f23a3ull }, { 0x4a4db7d86b33ce1cull, 0xb00061a3bd6a8f99ull },
    { 0x4a76692caf8a7b6cull, 0xbcbc32ce912bbcb9ull }, { 0x4aad7cb12a493cf9ull, 0xf429b3f8ab1792b8ull },
    { 0x4ac9e70b2bdf5016ull, 0x9ac043675bf3d5a3ull }, { 0x4ad3b86a517232bdull, 0xe51a0f6019d421a0ull },
    { 0x4b4f8f15b26bb84eull, 0x2ecf56a4fa525485ull }, { 0x4b7f74c04e6bbdebull, 0xadd626ab161caaa1ull },
    { 0x4b82087767559fbcull, 0x1c7b6dcfe06f059bull }, { 0x4b82fd6e7bfd6433ull, 0x71d405c332ee4587ull },
    { 0x4bdd259faf82349cull, 0x295c6961ffd5e78bull }, { 0x4c3de5c76400f6b0ull, 0xaafe773503c027b9ull },
    { 0x4c5859af9533e414ull, 0x8e2a5a1e6b8c0887ull }, { 0x4ca8c597aaffeb68ull, 0x87118ee02c808d9bull },
    { 0x4cae61a73dbbbb5eull, 0xca4d741e910ef08dull }, { 0x4cb58cce00bc7fdcull, 0xf856418b2d4d1ab3ull },
    { 0x4ce004e9164d2c5aull, 0x09ebbfabf6a00a95ull }, { 0x4ce65becb1ad87c7ull, 0xe0fa118e059684a5ull },
    { 0x4d0b9c739278382cull, 0x7c66d351b19ce28bull }, { 0x4d4d3d2eba5c5c48ull, 0x1a0b20957bf5be9dull },
    { 0x4d600a8c25dd97f5ull, 0x62d443f36ef39ea6ull }, { 0x4d97e80cee4dd67dull, 0x98a6c35dd0f0a88cull },
    { 0x4dbac2b309c37e1aull, 0x653f6dc9fa50269eull }, { 0x4df12c835569d6c4ull, 0x10b3d809e9a2b1b8ull },
    { 0x4e7f68e1172b7001ull, 0xd815eb78d19fe68full }, { 0x4e8f657c9f0d143aull, 0x8b04cd6db83a2b9full },
    { 0x4eb47c6b7c691c03ull, 0xaaed5efe8e89689aull }, { 0x4eeeb66bb0dda6d4ull, 0xff8cade5d5a93692ull },
    { 0x4f0310c89d5daae3ull, 0x72a66128d99b5da8ull }, { 0x4f3f2a41fb1c7db4ull, 0x81e45d203be97da1ull },
    { 0x4f47a7308afed6c5ull, 0x81aef208461e2cb0ull }, { 0x4f76acc04e6da33eull, 0xb4b97bcbb2c75881ull },
    { 0x4f7c481c7e52d861ull, 0xbf8605d91162d287ull }, { 0x4f83640dc6e845b2ull, 0x818db334fcbd12b9ull },
    { 0x4f8d738245076001ull, 0xbad46cbaa6bdf2beull }, { 0x4fa6aefe2025c7e3ull, 0xaf9e42dedc35e18cull },
    { 0x4fb564fd34b41544ull, 0x14bf12ddb176da8eull }, { 0x4fba7a9bbbfeb648ull, 0x1700ad84df7fd4a5ull },
    { 0x4fda42797d0c107eull, 0x9acb71923577e2a7ull }, { 0x4fdd7367ba69e517ull, 0x657dc81f340f2d8eull },
};
inline constexpr uint64_t kForgetUs = 20000000, kNoTrackUs = 2000000, kOwnBlastUs = 9000000, kSettleUs = 50000;

inline const Kind* Of(const uint8_t repo[16]) {
    uint64_t k[2]; std::memcpy(k, repo, 16);
    for (const Kind& f : kKinds) if (f.lo == k[0] && f.hi == k[1]) return &f;
    return nullptr;
}
inline bool Blasts(const uint8_t repo[16]) {
    uint64_t k[2]; std::memcpy(k, repo, 16);
    for (const Id& b : kBlasts) if (b.lo == k[0] && b.hi == k[1]) return true;
    return false;
}

struct Copy {
    uint64_t sinceUs = 0, readyUs = 0, shotUs = 0; bool asked = false, npc = false, together = false, lit = false, went = false, shot = false, blown = false, gone = false, blast = false, missed = false;
    bool Light(bool here) const { return here && !blast && !lit && !blown; }
    bool Stays() const { return KeepsLying() || (blast && blown); }
    bool Blow(uint64_t now) const { return blast && !shot && !blown && readyUs && now >= readyUs + kSettleUs; }
    bool Shoot() const { return lit && went && together && !shot && !blown; }
    bool KeepsLying() const { return (lit || blast) && !blown; }
    bool HideNow(uint64_t now) const { return gone && !blown && now - sinceUs > kOwnBlastUs; }
    bool Done(uint64_t now) const { return now - sinceUs > kForgetUs || (blown && now - sinceUs > kOwnBlastUs); }
};
}
