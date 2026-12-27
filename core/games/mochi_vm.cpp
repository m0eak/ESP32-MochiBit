#include "games/mochi_vm.hpp"
#include "engine/save_backup.hpp"
#include "games/game_registry.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

namespace tama::games {

namespace {

uint16_t get_u16_le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t get_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint32_t compute_mgm_crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    crc = msav_detail::crc32_update(crc, data, 28u);
    if (len > MGM_HEADER_BYTES) {
        crc = msav_detail::crc32_update(crc, data + MGM_HEADER_BYTES, len - MGM_HEADER_BYTES);
    }
    return ~crc;
}

bool validate_mgm_label(const uint8_t raw[6], std::string& out_label) {
    out_label.clear();
    if (raw[5] != 0u) return false;
    bool seen_nul = false;
    bool has_non_space = false;
    for (size_t i = 0; i < 6u; ++i) {
        const uint8_t b = raw[i];
        if (b == 0u) {
            seen_nul = true;
            continue;
        }
        if (seen_nul) return false;
        const bool ok = (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') || b == ' ' || b == '/' || b == '-';
        if (!ok) return false;
        if (b != ' ') has_non_space = true;
        out_label.push_back(static_cast<char>(b));
    }
    return !out_label.empty() && out_label.size() <= 5u && has_non_space;
}

int opcode_operand_len(uint8_t op) {
    switch (op) {
        case vm_op::HALT:
        case vm_op::POP:
        case vm_op::DUP:
        case vm_op::SWAP:
        case vm_op::OVER:
        case vm_op::ADD:
        case vm_op::SUB:
        case vm_op::MUL:
        case vm_op::DIV:
        case vm_op::MOD:
        case vm_op::NEG:
        case vm_op::ABS:
        case vm_op::AND:
        case vm_op::OR:
        case vm_op::XOR:
        case vm_op::SHL:
        case vm_op::SHR:
        case vm_op::EQ:
        case vm_op::NEQ:
        case vm_op::LT:
        case vm_op::LE:
        case vm_op::GT:
        case vm_op::GE:
        case vm_op::LOAD:
        case vm_op::STORE:
        case vm_op::RET:
            return 0;
        case vm_op::PUSH_I8:
        case vm_op::LOAD_I:
        case vm_op::STORE_I:
        case vm_op::SYS:
            return 1;
        case vm_op::PUSH_I16:
        case vm_op::JMP:
        case vm_op::JZ:
        case vm_op::JNZ:
        case vm_op::CALL:
            return 2;
        case vm_op::PUSH_I32:
            return 4;
        default:
            return -1;
    }
}

bool is_valid_syscall(uint8_t id) {
    switch (id) {
        case vm_sys::INPUT:
        case vm_sys::TOUCH_X:
        case vm_sys::TOUCH_Y:
        case vm_sys::ELAPSED_MS:
        case vm_sys::RAND:
        case vm_sys::PIXEL:
        case vm_sys::RECT:
        case vm_sys::TEXT:
        case vm_sys::DRAW_SPRITE:
        case vm_sys::DRAW_PET:
        case vm_sys::SFX:
        case vm_sys::FINISH:
            return true;
        default:
            return false;
    }
}

bool verify_bytecode_static(
    const uint8_t* code,
    uint16_t code_size,
    uint16_t entry_init,
    uint16_t entry_tick,
    const char** err
) {
    if (!code || code_size == 0u || code_size > MGM_MAX_CODE_BYTES) {
        if (err) *err = "bad code size";
        return false;
    }
    std::array<uint8_t, (MGM_MAX_CODE_BYTES + 7u) / 8u> boundary{};
    auto set_boundary = [&](size_t idx) {
        boundary[idx >> 3u] |= static_cast<uint8_t>(1u << (idx & 7u));
    };
    auto is_boundary = [&](size_t idx) -> bool {
        return (boundary[idx >> 3u] & static_cast<uint8_t>(1u << (idx & 7u))) != 0u;
    };
    size_t pc = 0u;
    while (pc < code_size) {
        set_boundary(pc);
        const uint8_t op = code[pc];
        const int oplen = opcode_operand_len(op);
        if (oplen < 0) {
            if (err) *err = "unknown opcode";
            return false;
        }
        if (pc + 1u + static_cast<size_t>(oplen) > code_size) {
            if (err) *err = "truncated instruction";
            return false;
        }
        if (op == vm_op::SYS) {
            if (!is_valid_syscall(code[pc + 1u])) {
                if (err) *err = "unknown syscall";
                return false;
            }
        }
        pc += 1u + static_cast<size_t>(oplen);
    }

    if (entry_init >= code_size || !is_boundary(entry_init)) {
        if (err) *err = "entry_init not on instruction boundary";
        return false;
    }
    if (entry_tick >= code_size || !is_boundary(entry_tick)) {
        if (err) *err = "entry_tick not on instruction boundary";
        return false;
    }

    // Second pass: verify every branch / call target lands on a valid instruction boundary
    pc = 0u;
    while (pc < code_size) {
        const uint8_t op = code[pc];
        const int oplen = opcode_operand_len(op);
        if (op == vm_op::JMP || op == vm_op::JZ || op == vm_op::JNZ || op == vm_op::CALL) {
            const uint16_t target = get_u16_le(code + pc + 1u);
            if (target >= code_size || !is_boundary(target)) {
                if (err) *err = "invalid branch/call target";
                return false;
            }
        }
        pc += 1u + static_cast<size_t>(oplen);
    }
    return true;
}

int32_t arith_shr_i32(int32_t a, uint32_t shift) {
    const uint32_t s = shift & 31u;
    if (s == 0u) return a;
    const uint32_t ua = static_cast<uint32_t>(a);
    if (a >= 0) {
        return static_cast<int32_t>(ua >> s);
    }
    const uint32_t fill = ~0u << (32u - s);
    return static_cast<int32_t>((ua >> s) | fill);
}

void draw_sprite_clipped_top(
    render::DotCanvas& canvas,
    int dst_x, int dst_y,
    const uint8_t* src, int sw, int sh,
    uint8_t palette_offset,
    bool flip_x,
    int min_y
) {
    if (!src || sw <= 0 || sh <= 0) return;
    const int sy0 = std::max(0, min_y - dst_y);
    const int sy1 = std::min(sh, render::LOGICAL_H - dst_y);
    const int sx0 = std::max(0, -dst_x);
    const int sx1 = std::min(sw, render::LOGICAL_W - dst_x);
    if (sy0 >= sy1 || sx0 >= sx1) return;
    for (int sy = sy0; sy < sy1; ++sy) {
        const int py = dst_y + sy;
        for (int sx = sx0; sx < sx1; ++sx) {
            const uint8_t idx = src[sy * sw + (flip_x ? (sw - 1 - sx) : sx)];
            if (idx == 0u) continue;
            canvas.set_pixel(dst_x + sx, py, static_cast<uint8_t>(palette_offset + idx));
        }
    }
}

void draw_sprite_scaled_clipped_top(
    render::DotCanvas& canvas,
    int dst_x, int dst_y,
    const uint8_t* src, int sw, int sh,
    int dst_w, int dst_h,
    uint8_t palette_offset,
    bool flip_x,
    int min_y
) {
    if (!src || sw <= 0 || sh <= 0 || dst_w <= 0 || dst_h <= 0) return;
    const int dy0 = std::max(0, min_y - dst_y);
    const int dy1 = std::min(dst_h, render::LOGICAL_H - dst_y);
    const int dx0 = std::max(0, -dst_x);
    const int dx1 = std::min(dst_w, render::LOGICAL_W - dst_x);
    if (dy0 >= dy1 || dx0 >= dx1) return;
    for (int dy = dy0; dy < dy1; ++dy) {
        const int py = dst_y + dy;
        const int sy = (dy * sh) / dst_h;
        for (int dx = dx0; dx < dx1; ++dx) {
            const int sx_raw = (dx * sw) / dst_w;
            const int sx = flip_x ? (sw - 1 - sx_raw) : sx_raw;
            const uint8_t idx = src[sy * sw + sx];
            if (idx == 0u) continue;
            canvas.set_pixel(dst_x + dx, py, static_cast<uint8_t>(palette_offset + idx));
        }
    }
}

struct MgmValidatedSlices {
    size_t pal_off = 0;
    size_t icon_off = 0;
    size_t icon_bytes = 0;
    size_t sprite_tbl_off = 0;
    size_t sprite_data_off = 0;
    size_t const_off = 0;
    size_t code_off = 0;
};

bool validate_mgm_in_place(
    const std::string& id,
    const uint8_t* data,
    size_t len,
    MgmMeta& out_meta,
    MgmValidatedSlices& slices,
    const char** err
) {
    auto fail = [&](const char* msg) {
        if (err) *err = msg;
        return false;
    };
    if (!is_strict_game_id(id) || is_reserved_game_id(id)) {
        return fail("invalid or reserved game id");
    }
    if (!data || len < MGM_HEADER_BYTES || len > MGM_MAX_BYTES) {
        return fail("bad file size (must be 32..8192 B)");
    }
    if (std::memcmp(data, "MGM1", 4u) != 0) {
        return fail("bad magic (expected MGM1)");
    }
    if (data[4] != MGM_VERSION_1) return fail("unsupported .mgm version");
    if (data[5] != MGM_VM_API_V1) return fail("unsupported vm_api_version");
    const uint8_t flags = data[6];
    if ((flags & ~MGM_FLAG_USES_PET_SPRITE) != 0u) return fail("unknown flags set");
    const uint8_t sprite_count = data[7];
    const uint8_t pal_size = data[8];
    const uint8_t icon_w = data[9];
    const uint8_t icon_h = data[10];
    if (data[11] != 0u) return fail("reserved header byte must be 0");

    if (sprite_count > MGM_MAX_SPRITES) return fail("sprite_count > 8");
    if (pal_size < MGM_MIN_PALETTE || pal_size > MGM_MAX_PALETTE) return fail("palette_size must be 2..32");
    if (icon_w < MGM_MIN_ICON_DIM || icon_w > MGM_MAX_ICON_DIM ||
        icon_h < MGM_MIN_ICON_DIM || icon_h > MGM_MAX_ICON_DIM) {
        return fail("icon dimensions must be 8..16");
    }

    const uint16_t entry_init = get_u16_le(data + 12u);
    const uint16_t entry_tick = get_u16_le(data + 14u);
    const uint16_t code_size = get_u16_le(data + 16u);
    const uint16_t const_size = get_u16_le(data + 18u);
    std::string label;
    if (!validate_mgm_label(data + 20u, label)) {
        return fail("invalid label (1..5 [A-Z0-9 /-] + NUL tail)");
    }
    const uint16_t sprite_data_size = get_u16_le(data + 26u);
    const uint32_t stored_crc = get_u32_le(data + 28u);

    if (code_size == 0u || code_size > MGM_MAX_CODE_BYTES) return fail("code_size must be 1..3072");
    if (const_size > MGM_MAX_CONST_BYTES) return fail("const_size > 512");
    if (sprite_data_size > MGM_MAX_SPRITE_DATA_BYTES) return fail("sprite_data_size > 3584");

    const size_t pal_bytes = static_cast<size_t>(pal_size) * 2u;
    const size_t icon_bytes = static_cast<size_t>(icon_w) * static_cast<size_t>(icon_h);
    const size_t sprite_tbl_bytes = static_cast<size_t>(sprite_count) * 4u;
    const size_t expected_len = MGM_HEADER_BYTES + pal_bytes + icon_bytes + sprite_tbl_bytes +
                                sprite_data_size + const_size + code_size;
    if (expected_len > MGM_MAX_BYTES || len != expected_len) {
        return fail("exact file length mismatch");
    }

    if (compute_mgm_crc32(data, len) != stored_crc) {
        return fail("CRC32 mismatch");
    }

    size_t off = MGM_HEADER_BYTES;
    slices.pal_off = off;
    off += pal_bytes;

    // Icon pixels validated in-place (each < min(P, 16), at least 1 non-zero pixel)
    slices.icon_off = off;
    slices.icon_bytes = icon_bytes;
    const uint8_t icon_pal_limit = std::min<uint8_t>(pal_size, 16u);
    bool icon_non_blank = false;
    for (size_t i = 0; i < icon_bytes; ++i) {
        const uint8_t px = data[off + i];
        if (px >= icon_pal_limit) return fail("icon pixel exceeds 16-color menu slot");
        if (px != 0u) icon_non_blank = true;
    }
    if (!icon_non_blank) return fail("icon is completely blank");
    off += icon_bytes;

    // Sprite table validated in-place with stack-allocated range array (zero heap alloc)
    slices.sprite_tbl_off = off;
    std::array<std::pair<size_t, size_t>, MGM_MAX_SPRITES> ranges{};
    for (uint8_t s = 0; s < sprite_count; ++s) {
        const uint8_t sw = data[off];
        const uint8_t sh = data[off + 1u];
        const uint16_t soff = get_u16_le(data + off + 2u);
        off += 4u;
        if (sw == 0u || sw > MGM_MAX_SPRITE_DIM || sh == 0u || sh > MGM_MAX_SPRITE_DIM) {
            return fail("sprite dimension out of 1..24");
        }
        const size_t send = static_cast<size_t>(soff) + static_cast<size_t>(sw) * static_cast<size_t>(sh);
        if (send > sprite_data_size) {
            return fail("sprite range exceeds sprite_data_size");
        }
        ranges[s] = {static_cast<size_t>(soff), send};
    }
    std::sort(ranges.begin(), ranges.begin() + sprite_count);
    for (uint8_t i = 1u; i < sprite_count; ++i) {
        if (ranges[i].first < ranges[i - 1u].second) {
            return fail("overlapping sprite pixel ranges");
        }
    }

    // Sprite pixel bytes validated in-place (every byte < palette_size)
    slices.sprite_data_off = off;
    for (size_t i = 0; i < sprite_data_size; ++i) {
        if (data[off + i] >= pal_size) return fail("sprite pixel index >= palette_size");
    }
    off += sprite_data_size;

    slices.const_off = off;
    off += const_size;

    // Bytecode static verification in-place (zero heap alloc)
    slices.code_off = off;
    if (!verify_bytecode_static(data + off, code_size, entry_init, entry_tick, err)) {
        return false;
    }

    out_meta = MgmMeta{};
    out_meta.id = id;
    out_meta.label = std::move(label);
    out_meta.flags = flags;
    out_meta.sprite_count = sprite_count;
    out_meta.palette_size = pal_size;
    out_meta.icon_w = icon_w;
    out_meta.icon_h = icon_h;
    out_meta.entry_init = entry_init;
    out_meta.entry_tick = entry_tick;
    out_meta.code_size = code_size;
    out_meta.const_size = const_size;
    out_meta.sprite_data_size = sprite_data_size;
    return true;
}

} // namespace

bool validate_mgm_binary_cstr(
    const std::string& id,
    const uint8_t* data,
    size_t len,
    MgmMeta& out_meta,
    const char** out_err
) {
    MgmMeta meta{};
    MgmValidatedSlices sl{};
    if (!validate_mgm_in_place(id, data, len, meta, sl, out_err)) {
        return false;
    }
    out_meta = std::move(meta);
    return true;
}

bool parse_mgm_pack(const std::string& id, const uint8_t* data, size_t len, MgmPack& out, std::string* err) {
    MgmMeta meta{};
    MgmValidatedSlices sl{};
    const char* cstr_err = nullptr;
    if (!validate_mgm_in_place(id, data, len, meta, sl, err ? &cstr_err : nullptr)) {
        if (err && cstr_err) *err = cstr_err;
        return false;
    }

    MgmPack parsed{};
    parsed.meta = std::move(meta);

    parsed.palette_rgb565.resize(parsed.meta.palette_size);
    for (uint8_t i = 0; i < parsed.meta.palette_size; ++i) {
        parsed.palette_rgb565[i] = get_u16_le(data + sl.pal_off + static_cast<size_t>(i) * 2u);
    }
    parsed.palette_rgb565[0] = 0u;

    parsed.icon_pixels.assign(data + sl.icon_off, data + sl.icon_off + sl.icon_bytes);

    parsed.sprites.resize(parsed.meta.sprite_count);
    for (uint8_t s = 0; s < parsed.meta.sprite_count; ++s) {
        const size_t soff = sl.sprite_tbl_off + static_cast<size_t>(s) * 4u;
        parsed.sprites[s] = MgmSpriteDesc{data[soff], data[soff + 1u], get_u16_le(data + soff + 2u)};
    }

    parsed.sprite_pixels.assign(data + sl.sprite_data_off, data + sl.sprite_data_off + parsed.meta.sprite_data_size);
    parsed.const_pool.assign(data + sl.const_off, data + sl.const_off + parsed.meta.const_size);
    parsed.bytecode.assign(data + sl.code_off, data + sl.code_off + parsed.meta.code_size);

    out = std::move(parsed);
    return true;
}

bool parse_mgm_meta_and_icon(
    const std::string& id,
    const uint8_t* data,
    size_t len,
    MgmMeta& out_meta,
    std::vector<uint16_t>* out_palette,
    std::vector<uint8_t>* out_icon,
    std::string* err
) {
    MgmMeta meta{};
    MgmValidatedSlices sl{};
    const char* cstr_err = nullptr;
    if (!validate_mgm_in_place(id, data, len, meta, sl, err ? &cstr_err : nullptr)) {
        if (err && cstr_err) *err = cstr_err;
        return false;
    }
    if (out_palette) {
        out_palette->resize(meta.palette_size);
        for (uint8_t i = 0; i < meta.palette_size; ++i) {
            (*out_palette)[i] = get_u16_le(data + sl.pal_off + static_cast<size_t>(i) * 2u);
        }
        (*out_palette)[0] = 0u;
    }
    if (out_icon) {
        out_icon->assign(data + sl.icon_off, data + sl.icon_off + sl.icon_bytes);
    }
    out_meta = std::move(meta);
    return true;
}

bool parse_mgm_meta_and_icon_fixed(
    const std::string& id,
    const uint8_t* data,
    size_t len,
    MgmMeta& out_meta,
    uint16_t out_palette[MGM_MAX_PALETTE],
    uint8_t& out_palette_size,
    uint8_t out_icon[MGM_MAX_ICON_DIM * MGM_MAX_ICON_DIM],
    std::string* err
) {
    out_palette_size = 0;
    MgmMeta meta{};
    MgmValidatedSlices sl{};
    const char* cstr_err = nullptr;
    if (!validate_mgm_in_place(id, data, len, meta, sl, err ? &cstr_err : nullptr)) {
        if (err && cstr_err) *err = cstr_err;
        return false;
    }
    if (out_palette) {
        const uint8_t cnt = std::min<uint8_t>(meta.palette_size, MGM_MAX_PALETTE);
        for (uint8_t i = 0; i < cnt; ++i) {
            out_palette[i] = get_u16_le(data + sl.pal_off + static_cast<size_t>(i) * 2u);
        }
        if (cnt > 0) out_palette[0] = 0u;
        out_palette_size = cnt;
    }
    if (out_icon && sl.icon_bytes <= static_cast<size_t>(MGM_MAX_ICON_DIM) * MGM_MAX_ICON_DIM) {
        std::memcpy(out_icon, data + sl.icon_off, sl.icon_bytes);
    }
    out_meta = std::move(meta);
    return true;
}

MochiVmGame::MochiVmGame(RawTag, uint32_t rng_seed)
    : rng_state_(rng_seed ? rng_seed : 0x54414D41u) {}

MochiVmGame::MochiVmGame(MgmPack pack, uint32_t rng_seed)
    : meta_(pack.meta),
      owned_pack_(std::move(pack)),
      rng_state_(rng_seed ? rng_seed : 0x54414D41u) {
    palette_size_ = static_cast<uint8_t>(std::min<size_t>(owned_pack_.palette_rgb565.size(), MGM_MAX_PALETTE));
    for (uint8_t i = 0; i < palette_size_; ++i) {
        palette_rgb565_[i] = owned_pack_.palette_rgb565[i];
    }
    if (palette_size_ > 0) palette_rgb565_[0] = 0u;
    sprite_count_ = static_cast<uint8_t>(std::min<size_t>(owned_pack_.sprites.size(), MGM_MAX_SPRITES));
    for (uint8_t s = 0; s < sprite_count_; ++s) {
        sprites_[s] = owned_pack_.sprites[s];
    }
    sprite_pixels_ = owned_pack_.sprite_pixels.data();
    sprite_data_size_ = owned_pack_.sprite_pixels.size();
    const_pool_ = owned_pack_.const_pool.data();
    const_size_ = owned_pack_.const_pool.size();
    bytecode_ = owned_pack_.bytecode.data();
    code_size_ = owned_pack_.bytecode.size();
}

namespace {
RawAllocFn g_mgm_raw_alloc_fn = nullptr;

void* fail_alloc_fn(size_t) {
    return nullptr;
}

void* mgm_raw_alloc(size_t n) {
    return g_mgm_raw_alloc_fn ? g_mgm_raw_alloc_fn(n) : std::malloc(n);
}
} // namespace

void set_mgm_raw_alloc_for_test(RawAllocFn fn) {
    g_mgm_raw_alloc_fn = fn;
}

void set_mgm_alloc_fail_for_test(bool fail) {
    g_mgm_raw_alloc_fn = fail ? &fail_alloc_fn : nullptr;
}

bool MgmRawBuffer::allocate(size_t n) {
    data.reset();
    size = 0;
    if (n == 0 || n > MGM_MAX_BYTES) {
        return false;
    }
    uint8_t* raw = static_cast<uint8_t*>(mgm_raw_alloc(n));
    if (!raw) {
        return false;
    }
    data.reset(raw);
    size = n;
    return true;
}

bool MgmRawBuffer::copy_from(const uint8_t* src, size_t n) {
    if (!src || !allocate(n)) {
        return false;
    }
    std::memcpy(data.get(), src, n);
    return true;
}

std::unique_ptr<MochiVmGame> MochiVmGame::create_from_raw(
    const std::string& id,
    MgmRawBuffer&& raw_bytes,
    uint32_t rng_seed,
    std::string* err
) {
    if (!raw_bytes) {
        if (err) *err = "empty .mgm buffer";
        return nullptr;
    }
    MgmMeta meta{};
    MgmValidatedSlices sl{};
    const char* cstr_err = nullptr;
    if (!validate_mgm_in_place(id, raw_bytes.data.get(), raw_bytes.size, meta, sl, err ? &cstr_err : nullptr)) {
        if (err && cstr_err) *err = cstr_err;
        return nullptr;
    }
    void* mem = mgm_raw_alloc(sizeof(MochiVmGame));
    if (!mem) {
        if (err) *err = "out of memory";
        return nullptr;
    }
    // Placement new into malloc storage; MochiVmGame::operator delete pairs with std::free.
    std::unique_ptr<MochiVmGame> vm(::new (mem) MochiVmGame(RawTag{}, rng_seed));
    vm->meta_ = std::move(meta);
    vm->raw_pack_ = std::move(raw_bytes);
    const uint8_t* base = vm->raw_pack_.data.get();
    vm->palette_size_ = vm->meta_.palette_size;
    for (uint8_t i = 0; i < vm->palette_size_; ++i) {
        vm->palette_rgb565_[i] = get_u16_le(base + sl.pal_off + static_cast<size_t>(i) * 2u);
    }
    if (vm->palette_size_ > 0) vm->palette_rgb565_[0] = 0u;
    vm->sprite_count_ = vm->meta_.sprite_count;
    for (uint8_t s = 0; s < vm->sprite_count_; ++s) {
        const size_t soff = sl.sprite_tbl_off + static_cast<size_t>(s) * 4u;
        vm->sprites_[s] = MgmSpriteDesc{base[soff], base[soff + 1u], get_u16_le(base + soff + 2u)};
    }
    vm->sprite_pixels_ = base + sl.sprite_data_off;
    vm->sprite_data_size_ = vm->meta_.sprite_data_size;
    vm->const_pool_ = base + sl.const_off;
    vm->const_size_ = vm->meta_.const_size;
    vm->bytecode_ = base + sl.code_off;
    vm->code_size_ = vm->meta_.code_size;
    return vm;
}

uint8_t MochiVmGame::map_color(int32_t c) const {
    if (c >= 0 && c <= 9) {
        return static_cast<uint8_t>(c);
    }
    if (c >= 16 && c < 16 + static_cast<int32_t>(palette_size_)) {
        return static_cast<uint8_t>(render::pal::GAME_PAL_BASE + (c - 16));
    }
    return render::pal::UI_FG;
}

uint32_t MochiVmGame::next_rand() {
    uint32_t x = rng_state_ ? rng_state_ : 0x54414D41u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state_ = x;
    return x;
}

bool MochiVmGame::push(int32_t v) {
    if (sp_ >= VM_STACK_SIZE) {
        set_trap("stack_overflow");
        return false;
    }
    stack_[sp_++] = v;
    return true;
}

bool MochiVmGame::pop(int32_t& out) {
    if (sp_ == 0u) {
        set_trap("stack_underflow");
        return false;
    }
    out = stack_[--sp_];
    return true;
}

void MochiVmGame::set_trap(const char* reason) {
    if (!trapped_) {
        trapped_ = true;
        trap_reason_.assign(reason ? reason : "vm_trap");
    }
}

GameOutcome MochiVmGame::init(GameHost& host) {
    sp_ = 0u;
    csp_ = 0u;
    std::memset(mem_, 0, sizeof(mem_));
    cmd_count_ = 0u;
    pixels_written_ = 0u;
    sfx_calls_ = 0u;
    trapped_ = false;
    trap_reason_.clear();
    finished_ = false;
    finish_score_ = 0u;
    finish_max_score_ = 100u;
    init_done_ = true;

    // Load game custom RGB565 palette into DotBlitter slots 128..159 (32 colors max)
    if (palette_size_ > 0) {
        host.blitter.set_sub_palette(
            render::pal::GAME_PAL_BASE,
            palette_rgb565_.data(),
            palette_size_
        );
    }

    execute_entry(meta_.entry_init, VM_INIT_INSN_BUDGET, nullptr, host);
    last_pixels_written_ = pixels_written_;
    if (trapped_) {
        return GameOutcome::faulted(trap_reason_);
    }
    if (finished_) {
        return GameOutcome::finished(finish_score_, finish_max_score_, false);
    }
    return GameOutcome::running();
}

GameOutcome MochiVmGame::tick(const GameInput& input, GameHost& host) {
    if (trapped_) {
        return GameOutcome::faulted(trap_reason_);
    }
    if (finished_) {
        return GameOutcome::finished(finish_score_, finish_max_score_, false);
    }
    if (!init_done_) {
        const GameOutcome io = init(host);
        if (io.status != GameStatus::Running) return io;
    }

    cmd_count_ = 0u;
    pixels_written_ = 0u;
    sfx_calls_ = 0u;

    execute_entry(meta_.entry_tick, VM_TICK_INSN_BUDGET, &input, host);
    last_pixels_written_ = pixels_written_;

    if (trapped_) {
        return GameOutcome::faulted(trap_reason_);
    }
    if (finished_) {
        return GameOutcome::finished(finish_score_, finish_max_score_, false);
    }
    return GameOutcome::running();
}

void MochiVmGame::render(GameHost& host) const {
    if (trapped_) return;
    for (uint32_t i = 0u; i < cmd_count_; ++i) {
        const DrawCmd& c = cmds_[i];
        switch (c.kind) {
            case DrawCmdKind::Pixel:
                host.canvas.set_pixel(c.x, c.y, c.color);
                break;
            case DrawCmdKind::Rect:
                host.canvas.fill_rect(c.x, c.y, c.w, c.h, c.color);
                break;
            case DrawCmdKind::Text: {
                const size_t off = c.aux0;
                const size_t len = c.aux1;
                if (const_pool_ && off + len <= const_size_) {
                    host.canvas.draw_text_n(
                        c.x, c.y,
                        reinterpret_cast<const char*>(const_pool_ + off),
                        len,
                        c.color,
                        GAME_SAFE_TOP_Y
                    );
                }
                break;
            }
            case DrawCmdKind::Sprite: {
                if (sprite_pixels_ && c.aux0 < sprite_count_) {
                    const MgmSpriteDesc& sd = sprites_[c.aux0];
                    if (static_cast<size_t>(sd.offset) + static_cast<size_t>(sd.width) * static_cast<size_t>(sd.height) <= sprite_data_size_) {
                        draw_sprite_clipped_top(
                            host.canvas,
                            c.x, c.y,
                            sprite_pixels_ + sd.offset,
                            sd.width, sd.height,
                            render::pal::GAME_PAL_BASE,
                            c.aux1 != 0u,
                            GAME_SAFE_TOP_Y
                        );
                    }
                }
                break;
            }
            case DrawCmdKind::Pet: {
                const uint8_t* frame = host.active_pet.frame_data(static_cast<uint8_t>(c.aux0));
                draw_sprite_scaled_clipped_top(
                    host.canvas,
                    c.x, c.y,
                    frame,
                    host.active_pet.width, host.active_pet.height,
                    c.w, c.h,
                    render::pal::SPRITE_BASE,
                    c.aux1 != 0u,
                    GAME_SAFE_TOP_Y
                );
                break;
            }
        }
    }
}

bool MochiVmGame::execute_entry(uint16_t entry_pc, uint32_t insn_budget, const GameInput* input, GameHost& host) {
    const uint8_t* code = bytecode_;
    const size_t code_size = code_size_;
    size_t pc = entry_pc;
    sp_ = 0u;
    csp_ = 0u;
    uint32_t insns = 0u;
    const bool has_clk = host.has_monotonic_clock();
    const uint64_t start_us = has_clk ? host.monotonic_us() : 0ULL;
    auto check_wall_clock = [&]() -> bool {
        if (!has_clk) return true;
        const uint64_t now_us = host.monotonic_us();
        if (now_us >= start_us && (now_us - start_us) > VM_WALL_CLOCK_BUDGET_US) {
            set_trap("wall_clock_timeout");
            return false;
        }
        return true;
    };

    while (true) {
        if (!code || pc >= code_size) {
            set_trap("pc_out_of_bounds");
            last_insn_count_ = insns;
            return false;
        }
        if (insns >= insn_budget) {
            set_trap("insn_budget_exceeded");
            last_insn_count_ = insns;
            return false;
        }
        if ((insns & 63u) == 0u && !check_wall_clock()) {
            last_insn_count_ = insns;
            return false;
        }

        const uint8_t op = code[pc++];
        ++insns;

        switch (op) {
            case vm_op::HALT:
                last_insn_count_ = insns;
                return check_wall_clock();
            case vm_op::PUSH_I8: {
                if (pc >= code_size) { set_trap("truncated_imm"); last_insn_count_ = insns; return false; }
                const int8_t imm = static_cast<int8_t>(code[pc++]);
                if (!push(static_cast<int32_t>(imm))) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::PUSH_I16: {
                if (pc + 2u > code_size) { set_trap("truncated_imm"); last_insn_count_ = insns; return false; }
                const int16_t imm = static_cast<int16_t>(get_u16_le(code + pc));
                pc += 2u;
                if (!push(static_cast<int32_t>(imm))) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::PUSH_I32: {
                if (pc + 4u > code_size) { set_trap("truncated_imm"); last_insn_count_ = insns; return false; }
                const int32_t imm = static_cast<int32_t>(get_u32_le(code + pc));
                pc += 4u;
                if (!push(imm)) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::POP: {
                int32_t dummy = 0;
                if (!pop(dummy)) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::DUP: {
                if (sp_ == 0u) { set_trap("stack_underflow"); last_insn_count_ = insns; return false; }
                if (!push(stack_[sp_ - 1u])) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::SWAP: {
                if (sp_ < 2u) { set_trap("stack_underflow"); last_insn_count_ = insns; return false; }
                std::swap(stack_[sp_ - 1u], stack_[sp_ - 2u]);
                break;
            }
            case vm_op::OVER: {
                if (sp_ < 2u) { set_trap("stack_underflow"); last_insn_count_ = insns; return false; }
                if (!push(stack_[sp_ - 2u])) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::ADD:
            case vm_op::SUB:
            case vm_op::MUL: {
                int32_t b = 0, a = 0;
                if (!pop(b) || !pop(a)) { last_insn_count_ = insns; return false; }
                const uint32_t ua = static_cast<uint32_t>(a);
                const uint32_t ub = static_cast<uint32_t>(b);
                uint32_t ur = 0u;
                if (op == vm_op::ADD) ur = ua + ub;
                else if (op == vm_op::SUB) ur = ua - ub;
                else ur = ua * ub;
                if (!push(static_cast<int32_t>(ur))) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::DIV:
            case vm_op::MOD: {
                int32_t b = 0, a = 0;
                if (!pop(b) || !pop(a)) { last_insn_count_ = insns; return false; }
                if (b == 0) { set_trap("div_by_zero"); last_insn_count_ = insns; return false; }
                if (a == std::numeric_limits<int32_t>::min() && b == -1) {
                    set_trap("int32_div_overflow");
                    last_insn_count_ = insns;
                    return false;
                }
                const int32_t r = (op == vm_op::DIV) ? (a / b) : (a % b);
                if (!push(r)) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::NEG: {
                int32_t a = 0;
                if (!pop(a)) { last_insn_count_ = insns; return false; }
                const int32_t r = static_cast<int32_t>(0u - static_cast<uint32_t>(a));
                if (!push(r)) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::ABS: {
                int32_t a = 0;
                if (!pop(a)) { last_insn_count_ = insns; return false; }
                const int32_t r = (a < 0) ? static_cast<int32_t>(0u - static_cast<uint32_t>(a)) : a;
                if (!push(r)) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::AND:
            case vm_op::OR:
            case vm_op::XOR:
            case vm_op::SHL:
            case vm_op::SHR: {
                int32_t b = 0, a = 0;
                if (!pop(b) || !pop(a)) { last_insn_count_ = insns; return false; }
                int32_t r = 0;
                if (op == vm_op::AND) r = static_cast<int32_t>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
                else if (op == vm_op::OR) r = static_cast<int32_t>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
                else if (op == vm_op::XOR) r = static_cast<int32_t>(static_cast<uint32_t>(a) ^ static_cast<uint32_t>(b));
                else if (op == vm_op::SHL) r = static_cast<int32_t>(static_cast<uint32_t>(a) << (static_cast<uint32_t>(b) & 31u));
                else r = arith_shr_i32(a, static_cast<uint32_t>(b));
                if (!push(r)) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::EQ:
            case vm_op::NEQ:
            case vm_op::LT:
            case vm_op::LE:
            case vm_op::GT:
            case vm_op::GE: {
                int32_t b = 0, a = 0;
                if (!pop(b) || !pop(a)) { last_insn_count_ = insns; return false; }
                bool res = false;
                if (op == vm_op::EQ) res = (a == b);
                else if (op == vm_op::NEQ) res = (a != b);
                else if (op == vm_op::LT) res = (a < b);
                else if (op == vm_op::LE) res = (a <= b);
                else if (op == vm_op::GT) res = (a > b);
                else res = (a >= b);
                if (!push(res ? 1 : 0)) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::LOAD: {
                int32_t addr = 0;
                if (!pop(addr)) { last_insn_count_ = insns; return false; }
                if (addr < 0 || addr >= static_cast<int32_t>(VM_MEM_WORDS)) {
                    set_trap("mem_oob_load");
                    last_insn_count_ = insns;
                    return false;
                }
                if (!push(mem_[addr])) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::STORE: {
                int32_t val = 0, addr = 0;
                if (!pop(val) || !pop(addr)) { last_insn_count_ = insns; return false; }
                if (addr < 0 || addr >= static_cast<int32_t>(VM_MEM_WORDS)) {
                    set_trap("mem_oob_store");
                    last_insn_count_ = insns;
                    return false;
                }
                mem_[addr] = val;
                break;
            }
            case vm_op::LOAD_I: {
                if (pc >= code_size) { set_trap("truncated_imm"); last_insn_count_ = insns; return false; }
                const uint8_t addr = code[pc++];
                if (!push(mem_[addr])) { last_insn_count_ = insns; return false; }
                break;
            }
            case vm_op::STORE_I: {
                if (pc >= code_size) { set_trap("truncated_imm"); last_insn_count_ = insns; return false; }
                const uint8_t addr = code[pc++];
                int32_t val = 0;
                if (!pop(val)) { last_insn_count_ = insns; return false; }
                mem_[addr] = val;
                break;
            }
            case vm_op::JMP: {
                if (pc + 2u > code_size) { set_trap("truncated_imm"); last_insn_count_ = insns; return false; }
                pc = get_u16_le(code + pc);
                break;
            }
            case vm_op::JZ:
            case vm_op::JNZ: {
                if (pc + 2u > code_size) { set_trap("truncated_imm"); last_insn_count_ = insns; return false; }
                const uint16_t target = get_u16_le(code + pc);
                pc += 2u;
                int32_t cond = 0;
                if (!pop(cond)) { last_insn_count_ = insns; return false; }
                const bool take = (op == vm_op::JZ) ? (cond == 0) : (cond != 0);
                if (take) pc = target;
                break;
            }
            case vm_op::CALL: {
                if (pc + 2u > code_size) { set_trap("truncated_imm"); last_insn_count_ = insns; return false; }
                const uint16_t target = get_u16_le(code + pc);
                pc += 2u;
                if (csp_ >= VM_CALL_STACK_SIZE) {
                    set_trap("call_stack_overflow");
                    last_insn_count_ = insns;
                    return false;
                }
                call_stack_[csp_++] = static_cast<uint16_t>(pc);
                pc = target;
                break;
            }
            case vm_op::RET: {
                if (csp_ == 0u) {
                    last_insn_count_ = insns;
                    return check_wall_clock();
                }
                pc = call_stack_[--csp_];
                break;
            }
            case vm_op::SYS: {
                if (pc >= code_size) { set_trap("truncated_imm"); last_insn_count_ = insns; return false; }
                const uint8_t sys_id = code[pc++];
                if (!handle_syscall(sys_id, input, host)) {
                    last_insn_count_ = insns;
                    return false;
                }
                break;
            }
            default:
                set_trap("illegal_opcode");
                last_insn_count_ = insns;
                return false;
        }
    }
}

bool MochiVmGame::handle_syscall(uint8_t sys_id, const GameInput* input, GameHost& host) {
    auto charge_draw = [&](uint32_t px_cost) -> bool {
        if (cmd_count_ >= VM_MAX_DRAW_CALLS) {
            set_trap("draw_call_budget_exceeded");
            return false;
        }
        if (pixels_written_ + px_cost > VM_MAX_PIXELS_PER_FRAME) {
            set_trap("pixel_budget_exceeded");
            return false;
        }
        pixels_written_ += px_cost;
        return true;
    };

    switch (sys_id) {
        case vm_sys::INPUT: {
            int32_t mask = 0;
            if (input) {
                if (input->left) mask |= 1;
                if (input->right) mask |= 2;
                if (input->ok) mask |= 4;
                if (input->touch_down) mask |= 8;
            }
            return push(mask);
        }
        case vm_sys::TOUCH_X:
            return push(input ? static_cast<int32_t>(input->touch_x) : 0);
        case vm_sys::TOUCH_Y:
            return push(input ? static_cast<int32_t>(input->touch_y) : 0);
        case vm_sys::ELAPSED_MS:
            return push(input ? static_cast<int32_t>(input->elapsed_ms) : 0);
        case vm_sys::RAND: {
            int32_t max_v = 0;
            if (!pop(max_v)) return false;
            if (max_v <= 0) return push(0);
            const uint32_t r = next_rand() % static_cast<uint32_t>(max_v);
            return push(static_cast<int32_t>(r));
        }
        case vm_sys::PIXEL: {
            int32_t col = 0, y = 0, x = 0;
            if (!pop(col) || !pop(y) || !pop(x)) return false;
            const bool vis = (x >= 0 && x < render::LOGICAL_W && y >= GAME_SAFE_TOP_Y && y < render::LOGICAL_H);
            if (!charge_draw(vis ? 1u : 0u)) return false;
            if (vis) {
                DrawCmd& c = cmds_[cmd_count_++];
                c.kind = DrawCmdKind::Pixel;
                c.x = static_cast<int16_t>(x);
                c.y = static_cast<int16_t>(y);
                c.color = map_color(col);
            } else {
                // Count invisible draw call against the 32-call cap without emitting a no-op
                ++cmd_count_;
                cmds_[cmd_count_ - 1u] = DrawCmd{DrawCmdKind::Rect, 0, GAME_SAFE_TOP_Y, 0, 0, 0, 0, 0};
            }
            return true;
        }
        case vm_sys::RECT: {
            int32_t col = 0, h = 0, w = 0, y = 0, x = 0;
            if (!pop(col) || !pop(h) || !pop(w) || !pop(y) || !pop(x)) return false;
            int64_t x0 = std::max<int64_t>(0, x);
            int64_t y0 = std::max<int64_t>(GAME_SAFE_TOP_Y, y);
            int64_t x1 = std::min<int64_t>(render::LOGICAL_W, static_cast<int64_t>(x) + std::max<int64_t>(0, w));
            int64_t y1 = std::min<int64_t>(render::LOGICAL_H, static_cast<int64_t>(y) + std::max<int64_t>(0, h));
            const int32_t cw = (x1 > x0) ? static_cast<int32_t>(x1 - x0) : 0;
            const int32_t ch = (y1 > y0) ? static_cast<int32_t>(y1 - y0) : 0;
            if (!charge_draw(static_cast<uint32_t>(cw) * static_cast<uint32_t>(ch))) return false;
            DrawCmd& c = cmds_[cmd_count_++];
            c.kind = DrawCmdKind::Rect;
            c.x = static_cast<int16_t>(x0);
            c.y = static_cast<int16_t>(y0);
            c.w = static_cast<int16_t>(cw);
            c.h = static_cast<int16_t>(ch);
            c.color = map_color(col);
            return true;
        }
        case vm_sys::TEXT: {
            int32_t col = 0, len = 0, coff = 0, y = 0, x = 0;
            if (!pop(col) || !pop(len) || !pop(coff) || !pop(y) || !pop(x)) return false;
            if (len < 0 || len > 16 || coff < 0 ||
                static_cast<size_t>(coff) + static_cast<size_t>(len) > const_size_) {
                set_trap("text_oob");
                return false;
            }
            if (!charge_draw(static_cast<uint32_t>(len) * 35u)) return false;
            DrawCmd& c = cmds_[cmd_count_++];
            c.kind = DrawCmdKind::Text;
            c.x = static_cast<int16_t>(std::clamp<int32_t>(x, -128, 127));
            c.y = static_cast<int16_t>(std::clamp<int32_t>(y, -128, 127));
            c.aux0 = static_cast<uint16_t>(coff);
            c.aux1 = static_cast<uint8_t>(len);
            c.color = map_color(col);
            return true;
        }
        case vm_sys::DRAW_SPRITE: {
            int32_t flip = 0, y = 0, x = 0, sidx = 0;
            if (!pop(flip) || !pop(y) || !pop(x) || !pop(sidx)) return false;
            if (sidx < 0 || static_cast<size_t>(sidx) >= sprite_count_) {
                set_trap("sprite_idx_oob");
                return false;
            }
            const MgmSpriteDesc& sd = sprites_[static_cast<size_t>(sidx)];
            int64_t x0 = std::max<int64_t>(0, x);
            int64_t y0 = std::max<int64_t>(GAME_SAFE_TOP_Y, y);
            int64_t x1 = std::min<int64_t>(render::LOGICAL_W, static_cast<int64_t>(x) + sd.width);
            int64_t y1 = std::min<int64_t>(render::LOGICAL_H, static_cast<int64_t>(y) + sd.height);
            const uint32_t cw = (x1 > x0) ? static_cast<uint32_t>(x1 - x0) : 0u;
            const uint32_t ch = (y1 > y0) ? static_cast<uint32_t>(y1 - y0) : 0u;
            if (!charge_draw(cw * ch)) return false;
            DrawCmd& c = cmds_[cmd_count_++];
            c.kind = DrawCmdKind::Sprite;
            c.x = static_cast<int16_t>(std::clamp<int32_t>(x, -64, 127));
            c.y = static_cast<int16_t>(std::clamp<int32_t>(y, -64, 127));
            c.aux0 = static_cast<uint16_t>(sidx);
            c.aux1 = (flip != 0) ? 1u : 0u;
            return true;
        }
        case vm_sys::DRAW_PET: {
            int32_t flip = 0, size = 0, y = 0, x = 0, fidx = 0;
            if (!pop(flip) || !pop(size) || !pop(y) || !pop(x) || !pop(fidx)) return false;
            if ((meta_.flags & MGM_FLAG_USES_PET_SPRITE) == 0u) {
                set_trap("pet_sprite_not_declared");
                return false;
            }
            const int32_t sz = std::clamp<int32_t>(size, 12, 32);
            int64_t x0 = std::max<int64_t>(0, x);
            int64_t y0 = std::max<int64_t>(GAME_SAFE_TOP_Y, y);
            int64_t x1 = std::min<int64_t>(render::LOGICAL_W, static_cast<int64_t>(x) + sz);
            int64_t y1 = std::min<int64_t>(render::LOGICAL_H, static_cast<int64_t>(y) + sz);
            const uint32_t cw = (x1 > x0) ? static_cast<uint32_t>(x1 - x0) : 0u;
            const uint32_t ch = (y1 > y0) ? static_cast<uint32_t>(y1 - y0) : 0u;
            if (!charge_draw(cw * ch)) return false;
            DrawCmd& c = cmds_[cmd_count_++];
            c.kind = DrawCmdKind::Pet;
            c.x = static_cast<int16_t>(std::clamp<int32_t>(x, -64, 127));
            c.y = static_cast<int16_t>(std::clamp<int32_t>(y, -64, 127));
            c.w = static_cast<int16_t>(sz);
            c.h = static_cast<int16_t>(sz);
            c.aux0 = static_cast<uint16_t>(fidx & 0xFF);
            c.aux1 = (flip != 0) ? 1u : 0u;
            return true;
        }
        case vm_sys::SFX: {
            int32_t sid = 0;
            if (!pop(sid)) return false;
            if (sfx_calls_ >= VM_MAX_SFX_PER_FRAME) {
                set_trap("sfx_budget_exceeded");
                return false;
            }
            ++sfx_calls_;
            switch (sid) {
                case 0: host.synth.play(audio::SfxId::Beep); break;
                case 1: host.synth.play(audio::SfxId::Happy); break;
                case 2: host.synth.play(audio::SfxId::Feed); break;
                case 3: host.synth.play(audio::SfxId::Alert); break;
                case 4: host.synth.play(audio::SfxId::EvolveFanfare); break;
                default:
                    set_trap("invalid_sfx_id");
                    return false;
            }
            return true;
        }
        case vm_sys::FINISH: {
            int32_t max_s = 0, score = 0;
            if (!pop(max_s) || !pop(score)) return false;
            if (!finished_) {
                finished_ = true;
                finish_score_ = static_cast<uint16_t>(std::clamp<int32_t>(score, 0, 65535));
                finish_max_score_ = static_cast<uint16_t>(std::clamp<int32_t>(max_s, 1, 65535));
            }
            return true;
        }
        default:
            set_trap("unknown_syscall");
            return false;
    }
}

} // namespace tama::games
