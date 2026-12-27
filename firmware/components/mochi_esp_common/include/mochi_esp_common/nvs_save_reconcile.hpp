#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace tama::esp32 {

enum class NvsBlobStatus : uint8_t {
    Ok = 0,
    RemoveFailed,
    NotFound,
    OtherError,
};

struct NvsWriteResult {
    bool ok = false;
    bool reinit_attempted = false;
    bool recovered_from_remove_failed = false;
    int drain_erases = 0;
};

// Reconciles an ESP-IDF multi-page NVS blob write against all ESP-IDF v5.5.5 failure modes
// (nvs.h:305-308, nvs_storage.cpp:101-180,470-550, nvs_page.cpp:828,846,1184, nvs_pagemanager.cpp:59-85):
//   1. If `slot_dirty` is set (cold boot or prior unresolved failure), drain ALL surviving versions
//      via `erase_key()` BEFORE reusing the slot.
//      - CRITICAL: `Page::alterEntryRangeState()` (span > 1, i.e. BLOB_DATA) returns an error on
//        flash failure WITHOUT marking the page INVALID (nvs_page.cpp:846). Therefore if `erase_key()`
//        returns an error (neither Ok nor NotFound), an orphaned BLOB_DATA chunk may remain on flash
//        while `key_exists()` becomes NotFound and `all_pages_valid()` stays true!
//      - On any `erase_key()` error, we keep `slot_dirty = true`, arm `verify_reinit_rem = 2` (covers
//        both VER_0 and VER_1), and fail closed immediately.
//   2. On retry while `verify_reinit_rem > 0`, Step 1 runs `reinit_nvs()` before draining (giving
//      `Storage::eraseOrphanDataBlobs()` a chance to clean transient orphans), and Step 3 ALWAYS
//      runs a post-write `reinit_nvs() + all_pages_valid() + readback == src` check: if a persistent
//      orphan BLOB_DATA chunk still sits on flash, `Storage::eraseMismatchedBlobIndexes()` discards
//      the new BLOB_IDX during `reinit_nvs()` and readback fails closed BEFORE returning ok=true!
//   3. On normal `set_blob() == Ok` with `verify_reinit_rem == 0`, checks `all_pages_valid()` AND
//      byte-for-byte readback == src (zero extra reinits on the healthy path).
template <typename SetBlobFn,
          typename ReinitNvsFn,
          typename AllPagesValidFn,
          typename GetBlobFn,
          typename KeyExistsFn,
          typename EraseKeyFn>
inline NvsWriteResult write_and_reconcile_nvs_blob(const void* src,
                                                   size_t len,
                                                   bool& slot_dirty,
                                                   uint8_t& verify_reinit_rem,
                                                   SetBlobFn&& set_blob,
                                                   ReinitNvsFn&& reinit_nvs,
                                                   AllPagesValidFn&& all_pages_valid,
                                                   GetBlobFn&& get_blob,
                                                   KeyExistsFn&& key_exists,
                                                   EraseKeyFn&& erase_key,
                                                   int max_drain_erases = 4) {
    NvsWriteResult res{};
    if (!src || len == 0) return res;

    std::vector<uint8_t> readback(len);
    auto readback_matches = [&](bool& got_mismatched_ok) -> bool {
        got_mismatched_ok = false;
        size_t actual = len;
        const NvsBlobStatus st = get_blob(readback.data(), actual);
        if (st != NvsBlobStatus::Ok) {
            return false;
        }
        if (actual == len && std::memcmp(readback.data(), src, len) == 0) {
            return true;
        }
        got_mismatched_ok = true;
        return false;
    };

    // Step 1: Scrub surviving versions when `slot_dirty` is set.
    if (slot_dirty) {
        if (!all_pages_valid() || verify_reinit_rem > 0) {
            res.reinit_attempted = true;
            if (!reinit_nvs() || !all_pages_valid()) {
                return res;
            }
        }
        for (int i = 0; i < max_drain_erases; ++i) {
            const NvsBlobStatus ex = key_exists();
            if (ex == NvsBlobStatus::NotFound) {
                if (!all_pages_valid()) {
                    res.reinit_attempted = true;
                    if (!reinit_nvs() || !all_pages_valid()) {
                        return res;
                    }
                    continue;
                }
                slot_dirty = false;
                break;
            }
            if (ex != NvsBlobStatus::Ok) {
                return res;
            }
            ++res.drain_erases;
            const NvsBlobStatus er = erase_key();
            if (er != NvsBlobStatus::Ok && er != NvsBlobStatus::NotFound) {
                // Index may have been erased while BLOB_DATA chunk erase failed without setting
                // PageState::INVALID. Keep slot unresolved and arm post-write reinit verification!
                slot_dirty = true;
                verify_reinit_rem = 2;
                return res;
            }
            if (!all_pages_valid()) {
                res.reinit_attempted = true;
                if (!reinit_nvs() || !all_pages_valid()) {
                    slot_dirty = true;
                    verify_reinit_rem = 2;
                    return res;
                }
            }
        }
        if (slot_dirty) {
            return res;
        }
    }

    // Step 2: Perform the blob write.
    const NvsBlobStatus set_st = set_blob(src, len);
    if (set_st == NvsBlobStatus::Ok) {
        if (all_pages_valid() && verify_reinit_rem == 0) {
            bool mismatched_ok = false;
            if (readback_matches(mismatched_ok)) {
                res.ok = true;
                return res;
            }
            // A surviving earlier duplicate shadowed the new write.
            while (mismatched_ok && res.drain_erases < max_drain_erases) {
                ++res.drain_erases;
                const NvsBlobStatus er = erase_key();
                if (er != NvsBlobStatus::Ok && er != NvsBlobStatus::NotFound) {
                    slot_dirty = true;
                    verify_reinit_rem = 2;
                    return res;
                }
                if (!all_pages_valid()) {
                    break;
                }
                if (readback_matches(mismatched_ok)) {
                    res.ok = true;
                    res.recovered_from_remove_failed = true;
                    return res;
                }
            }
            slot_dirty = true;
            if (all_pages_valid()) {
                return res;
            }
        }
        // Either hidden INVALID page or `verify_reinit_rem > 0` -> fall through to Step 3 reinit verification!
    } else if (set_st == NvsBlobStatus::RemoveFailed) {
        // Old BLOB_IDX may have been erased while its BLOB_DATA chunk failed to erase (leaving an
        // orphan of the previous version). Arm verify_reinit_rem=2 so even if this replacement
        // succeeds (decrementing 2->1), the next overwrite reusing the old version is STILL verified!
        if (verify_reinit_rem < 2) verify_reinit_rem = 2;
    } else {
        return res;
    }

    // Step 3: Re-initialize NVS per ESP-IDF nvs.h:305-308 and verify all pages + readback.
    // If an orphaned BLOB_DATA chunk survived on flash, Storage::eraseMismatchedBlobIndexes()
    // discards the new BLOB_IDX during reinit and readback_matches() fails closed here!
    slot_dirty = true;
    res.reinit_attempted = true;
    if (!reinit_nvs() || !all_pages_valid()) {
        if (verify_reinit_rem > 0) verify_reinit_rem = 2;
        return res;
    }

    bool mismatched_ok = false;
    if (readback_matches(mismatched_ok)) {
        slot_dirty = false;
        if (verify_reinit_rem > 0) --verify_reinit_rem;
        res.ok = true;
        res.recovered_from_remove_failed = true;
    } else {
        verify_reinit_rem = 2;
    }
    return res;
}

} // namespace tama::esp32
