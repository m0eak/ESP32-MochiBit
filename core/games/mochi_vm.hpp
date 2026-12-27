#pragma once
#include "games/mini_game.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace tama::games {

// Canonical `.mgm` v1 binary format limits (see docs/v1.3-plugin-architecture-design.md Section 7.2)
inline constexpr size_t MGM_HEADER_BYTES = 32u;
inline constexpr size_t MGM_MAX_BYTES = 8192u;
inline constexpr uint8_t MGM_VERSION_1 = 1u;
inline constexpr uint8_t MGM_VM_API_V1 = 1u;
inline constexpr uint8_t MGM_FLAG_USES_PET_SPRITE = 0x01u;
inline constexpr uint8_t MGM_MAX_SPRITES = 8u;
inline constexpr uint8_t MGM_MIN_PALETTE = 2u;
inline constexpr uint8_t MGM_MAX_PALETTE = 32u;
inline constexpr uint8_t MGM_MIN_ICON_DIM = 8u;
inline constexpr uint8_t MGM_MAX_ICON_DIM = 16u;
inline constexpr uint8_t MGM_MAX_SPRITE_DIM = 24u;
inline constexpr uint16_t MGM_MAX_CODE_BYTES = 3072u;
inline constexpr uint16_t MGM_MAX_CONST_BYTES = 512u;
inline constexpr uint16_t MGM_MAX_SPRITE_DATA_BYTES = 3584u;

// MochiVM v1 runtime hard safety budgets
inline constexpr uint32_t VM_INIT_INSN_BUDGET = 4000u;
inline constexpr uint32_t VM_TICK_INSN_BUDGET = 2000u;
inline constexpr uint32_t VM_MAX_DRAW_CALLS = 32u;
inline constexpr uint32_t VM_MAX_PIXELS_PER_FRAME = 4096u;
inline constexpr uint32_t VM_MAX_SFX_PER_FRAME = 2u;
inline constexpr uint64_t VM_WALL_CLOCK_BUDGET_US = 15000ULL;  // 15 ms hard cap per init/tick
inline constexpr size_t VM_STACK_SIZE = 64u;
inline constexpr size_t VM_CALL_STACK_SIZE = 16u;
inline constexpr size_t VM_MEM_WORDS = 256u;

// MochiVM v1 deterministic opcodes
namespace vm_op {
inline constexpr uint8_t HALT     = 0x00;
inline constexpr uint8_t PUSH_I8  = 0x01;
inline constexpr uint8_t PUSH_I16 = 0x02;
inline constexpr uint8_t PUSH_I32 = 0x03;
inline constexpr uint8_t POP      = 0x04;
inline constexpr uint8_t DUP      = 0x05;
inline constexpr uint8_t SWAP     = 0x06;
inline constexpr uint8_t OVER     = 0x07;

inline constexpr uint8_t ADD      = 0x10;
inline constexpr uint8_t SUB      = 0x11;
inline constexpr uint8_t MUL      = 0x12;
inline constexpr uint8_t DIV      = 0x13;
inline constexpr uint8_t MOD      = 0x14;
inline constexpr uint8_t NEG      = 0x15;
inline constexpr uint8_t ABS      = 0x16;

inline constexpr uint8_t AND      = 0x18;
inline constexpr uint8_t OR       = 0x19;
inline constexpr uint8_t XOR      = 0x1A;
inline constexpr uint8_t SHL      = 0x1B;
inline constexpr uint8_t SHR      = 0x1C;

inline constexpr uint8_t EQ       = 0x20;
inline constexpr uint8_t NEQ      = 0x21;
inline constexpr uint8_t LT       = 0x22;
inline constexpr uint8_t LE       = 0x23;
inline constexpr uint8_t GT       = 0x24;
inline constexpr uint8_t GE       = 0x25;

inline constexpr uint8_t LOAD     = 0x30;
inline constexpr uint8_t STORE    = 0x31;
inline constexpr uint8_t LOAD_I   = 0x32;
inline constexpr uint8_t STORE_I  = 0x33;

inline constexpr uint8_t JMP      = 0x40;
inline constexpr uint8_t JZ       = 0x41;
inline constexpr uint8_t JNZ      = 0x42;
inline constexpr uint8_t CALL     = 0x43;
inline constexpr uint8_t RET      = 0x44;

inline constexpr uint8_t SYS      = 0x50;
} // namespace vm_op

// MochiVM v1 syscall IDs
namespace vm_sys {
inline constexpr uint8_t INPUT       = 0x01;  // () -> bitmask (0=left, 1=right, 2=ok, 3=touch_down)
inline constexpr uint8_t TOUCH_X     = 0x02;  // () -> touch_x (0..79)
inline constexpr uint8_t TOUCH_Y     = 0x03;  // () -> touch_y (12..79)
inline constexpr uint8_t ELAPSED_MS  = 0x04;  // () -> elapsed_ms
inline constexpr uint8_t RAND        = 0x05;  // (max) -> 0..max-1 (0 if max <= 0)

inline constexpr uint8_t PIXEL       = 0x11;  // (x, y, color)
inline constexpr uint8_t RECT        = 0x12;  // (x, y, w, h, color)
inline constexpr uint8_t TEXT        = 0x13;  // (x, y, const_off, len, color)
inline constexpr uint8_t DRAW_SPRITE = 0x14;  // (sprite_idx, x, y, flip_x)
inline constexpr uint8_t DRAW_PET    = 0x15;  // (frame_idx, x, y, size, flip_x)

inline constexpr uint8_t SFX         = 0x20;  // (sfx_id: 0=Beep,1=Happy,2=Feed,3=Alert,4=EvolveFanfare)
inline constexpr uint8_t FINISH      = 0x30;  // (score, max_score)
} // namespace vm_sys

struct MgmSpriteDesc {
    uint8_t width = 0;
    uint8_t height = 0;
    uint16_t offset = 0;
};

struct MgmMeta {
    std::string id;
    std::string label;
    uint8_t flags = 0;
    uint8_t sprite_count = 0;
    uint8_t palette_size = 0;
    uint8_t icon_w = 0;
    uint8_t icon_h = 0;
    uint16_t entry_init = 0;
    uint16_t entry_tick = 0;
    uint16_t code_size = 0;
    uint16_t const_size = 0;
    uint16_t sprite_data_size = 0;
};

struct MgmPack {
    MgmMeta meta{};
    std::vector<uint16_t> palette_rgb565;   // 2..32 entries (index 0 = transparent)
    std::vector<uint8_t> icon_pixels;       // icon_w * icon_h indexed pixels (< min(P, 16))
    std::vector<MgmSpriteDesc> sprites;     // 0..8 descriptors
    std::vector<uint8_t> sprite_pixels;     // sprite_data_size bytes
    std::vector<uint8_t> const_pool;        // const_size bytes
    std::vector<uint8_t> bytecode;          // code_size bytes

    bool valid() const {
        return !bytecode.empty() && !palette_rgb565.empty() && !icon_pixels.empty();
    }
};

// Strictly parse and statically verify a `.mgm` v1 binary pack (CRC32, exact length, icon/sprites,
// instruction boundaries, jump/call targets, syscall IDs). NEVER executes bytecode.
bool parse_mgm_pack(const std::string& id, const uint8_t* data, size_t len, MgmPack& out, std::string* err = nullptr);

// Zero-heap static validator for HTTP upload handlers on -fno-exceptions 0-PSRAM boards:
// returns static literal error messages via const char** (never allocates std::string).
bool validate_mgm_binary_cstr(
    const std::string& id,
    const uint8_t* data,
    size_t len,
    MgmMeta& out_meta,
    const char** out_err = nullptr
);

// Validate header + icon + full static structure (used on boot scan / menu icon cache without keeping bytecode).
bool parse_mgm_meta_and_icon(
    const std::string& id,
    const uint8_t* data,
    size_t len,
    MgmMeta& out_meta,
    std::vector<uint16_t>* out_palette = nullptr,
    std::vector<uint8_t>* out_icon = nullptr,
    std::string* err = nullptr
);

// Zero-heap fixed-buffer icon & palette extraction for 0-PSRAM GameMenu rendering.
bool parse_mgm_meta_and_icon_fixed(
    const std::string& id,
    const uint8_t* data,
    size_t len,
    MgmMeta& out_meta,
    uint16_t out_palette[MGM_MAX_PALETTE],
    uint8_t& out_palette_size,
    uint8_t out_icon[MGM_MAX_ICON_DIM * MGM_MAX_ICON_DIM],
    std::string* err = nullptr
);

// Fallible bounded ownership buffer for `.mgm` packs (<= 8 KiB) on -fno-exceptions 0-PSRAM targets.
// Uses direct std::malloc/std::free (NEVER operator new(nothrow), which on ESP-IDF -fno-exceptions
// routes through __wrap___cxa_allocate_exception -> abort() when malloc returns nullptr!).
struct MallocByteDeleter {
    void operator()(uint8_t* p) const noexcept { std::free(p); }
};

struct MgmRawBuffer {
    std::unique_ptr<uint8_t[], MallocByteDeleter> data;
    size_t size = 0;

    bool allocate(size_t n);
    bool copy_from(const uint8_t* src, size_t n);
    void reset() {
        data.reset();
        size = 0;
    }
    explicit operator bool() const { return data != nullptr && size > 0; }
};

// Unit-test fault injection hook for deterministic underlying-malloc OOM testing.
using RawAllocFn = void* (*)(size_t);
void set_mgm_raw_alloc_for_test(RawAllocFn fn);
void set_mgm_alloc_fail_for_test(bool fail);

// Sandboxed IMiniGame implementation executing a validated `.mgm` v1 bytecode pack.
class MochiVmGame final : public IMiniGame {
public:
    static void* operator new(size_t sz) noexcept { return std::malloc(sz); }
    static void* operator new(size_t, void* p) noexcept { return p; }
    static void operator delete(void* p) noexcept { std::free(p); }
    static void operator delete(void*, void*) noexcept {}

    explicit MochiVmGame(MgmPack pack, uint32_t rng_seed = 0x54414D41u);

    // Zero-copy single-buffer constructor for 0-PSRAM devices: takes ownership of the <= 8 KiB raw `.mgm`
    // buffer and reads sprites/consts/bytecode directly via validated offsets without duplicating vectors.
    static std::unique_ptr<MochiVmGame> create_from_raw(
        const std::string& id,
        MgmRawBuffer&& raw_bytes,
        uint32_t rng_seed = 0x54414D41u,
        std::string* err = nullptr
    );

    const char* id() const override { return meta_.id.c_str(); }
    const char* label() const override { return meta_.label.c_str(); }
    bool handles_nav_ok_exit() const override { return false; }
    bool uses_bottom_hud_bar() const override { return false; }

    GameOutcome init(GameHost& host) override;
    GameOutcome tick(const GameInput& input, GameHost& host) override;
    void render(GameHost& host) const override;

    // Diagnostics for unit tests & cross-runtime parity harness
    bool has_trapped() const { return trapped_; }
    const FixedFaultReason& trap_reason() const { return trap_reason_; }
    uint32_t last_insn_count() const { return last_insn_count_; }
    uint32_t last_pixels_written() const { return last_pixels_written_; }

private:
    struct RawTag {};
    MochiVmGame(RawTag, uint32_t rng_seed);

    enum class DrawCmdKind : uint8_t {
        Pixel = 0,
        Rect,
        Text,
        Sprite,
        Pet,
    };

    struct DrawCmd {
        DrawCmdKind kind = DrawCmdKind::Pixel;
        int16_t x = 0;
        int16_t y = 0;
        int16_t w = 0;
        int16_t h = 0;
        uint16_t aux0 = 0;  // const_off or sprite_idx or frame_idx
        uint8_t aux1 = 0;   // len or flip_x
        uint8_t color = 0;  // mapped DotCanvas palette index
    };

    uint8_t map_color(int32_t c) const;
    uint32_t next_rand();
    bool execute_entry(uint16_t entry_pc, uint32_t insn_budget, const GameInput* input, GameHost& host);
    bool handle_syscall(uint8_t sys_id, const GameInput* input, GameHost& host);
    bool push(int32_t v);
    bool pop(int32_t& out);
    void set_trap(const char* reason);

    // Backing storage: either single raw `.mgm` buffer (zero-copy production path) or MgmPack (unit tests)
    MgmMeta meta_{};
    MgmRawBuffer raw_pack_{};
    MgmPack owned_pack_{};
    std::array<uint16_t, MGM_MAX_PALETTE> palette_rgb565_{};
    uint8_t palette_size_ = 0;
    std::array<MgmSpriteDesc, MGM_MAX_SPRITES> sprites_{};
    uint8_t sprite_count_ = 0;
    const uint8_t* sprite_pixels_ = nullptr;
    size_t sprite_data_size_ = 0;
    const uint8_t* const_pool_ = nullptr;
    size_t const_size_ = 0;
    const uint8_t* bytecode_ = nullptr;
    size_t code_size_ = 0;
    int32_t stack_[VM_STACK_SIZE]{};
    uint16_t call_stack_[VM_CALL_STACK_SIZE]{};
    int32_t mem_[VM_MEM_WORDS]{};
    uint32_t sp_ = 0;
    uint32_t csp_ = 0;
    uint32_t rng_state_ = 0x54414D41u;

    DrawCmd cmds_[VM_MAX_DRAW_CALLS]{};
    uint32_t cmd_count_ = 0;
    uint32_t pixels_written_ = 0;
    uint32_t sfx_calls_ = 0;
    uint32_t last_insn_count_ = 0;
    uint32_t last_pixels_written_ = 0;

    bool init_done_ = false;
    bool trapped_ = false;
    FixedFaultReason trap_reason_{};
    bool finished_ = false;
    uint16_t finish_score_ = 0;
    uint16_t finish_max_score_ = 100;
};

} // namespace tama::games
