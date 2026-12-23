// Code-patch cheats with their originals in a block that never runs.
// Copied from Breeze (core/code_patch.hpp); keep the two the same.
//
//   [Name]
//   C046E5E0                       if R14 != R14: never true, so the block never runs
//   04000000 AAAAAAAA ORIGINAL_A   the game's instruction at A
//   04000000 BBBBBBBB ORIGINAL_B
//   20000000                       end of the block
//   04000000 AAAAAAAA HACK_A       what the cheat writes
//   04000000 BBBBBBBB HACK_B
//
// The block comes first (a keypress conditional may wrap the whole cheat). It holds only
// 4-byte code stores, main relative (04000000) or R1 relative (04010000), each address once,
// and every address in it is written again later in the cheat. Breeze reads the originals to
// put the game's code back when the cheat is turned off; every cheat VM skips the block, so
// the original is never written while the cheat runs.
//
// The marker is C046E5E0 and not C046F5F0 on purpose: Breeze's dmntcht.c hands old-style ASM
// cheats to dmnt as "C046F5F0 | original | 20000000 | ... | hook" and turns that shape back
// when it reads them, so a cheat stored with C046F5F0 could not be told apart from it.
//
// Header only, no dependencies past the standard library: Breeze, emuhost and the PC tests
// include it as it is.
#pragma once

#include "cheat_words.h"
#include <cstdint>
#include <vector>

namespace breeze_core::codepatch {

constexpr uint32_t kNever = 0xC046E5E0u;  // C0 width 4, cond !=, R14 against R14
constexpr uint32_t kEnd = 0x20000000u;

struct Patch {
    uint32_t header = 0;    // the store's first word: 04000000, R1 bit 16, address bits 32-39
    uint32_t offset = 0;    // address bits 0-31
    uint32_t original = 0;  // the game's instruction
    uint32_t hack = 0;      // what the cheat writes there
};

inline bool is_code_store(uint32_t w) {
    // 0TMR00AA with T = 4, M = 0 (main), R = 0 or 1.
    return (w & 0xFFFEFF00u) == 0x04000000u;
}
inline bool uses_r1(const Patch &p) { return ((p.header >> 16) & 1) != 0; }
inline uint64_t rel_address(const Patch &p) { return ((uint64_t)(p.header & 0xFF) << 32) | p.offset; }
inline uint32_t store_header(uint64_t rel, bool r1) {
    return 0x04000000u | (r1 ? 0x00010000u : 0) | (uint32_t)((rel >> 32) & 0xFF);
}
inline bool same_address(const Patch &a, const Patch &b) {
    return a.header == b.header && a.offset == b.offset;
}

// How many words the opcode at op takes, as the cheat VM decodes it; 0 for one this does not
// know or that runs past the end. Callers treat 0 as "not a cheat this can read".
inline uint32_t opcode_words(const uint32_t *op, uint32_t left) {
    return breeze_cheat_words(op, left);
}

// Words of a keypress condition opening the cheat: 8kkkkkkk (1) or Breeze's extended
// C4r00000 kkkkkkkk kkkkkkkk (3); 0 when it does not open with one.
inline uint32_t key_length(const uint32_t *op, uint32_t n) {
    if (n >= 1 && (op[0] >> 28) == 0x8) return 1;
    if (n >= 3 && (op[0] >> 24) == 0xC4) return 3;
    return 0;
}

struct Parsed {
    std::vector<uint32_t> key; // the keypress condition wrapping the cheat (1 or 3 words), empty for none
    uint32_t block_at = 0;     // index of kNever
    uint32_t block_end = 0;    // index just after the block's kEnd
    std::vector<Patch> patches;
};

// Reads a cheat in the form above. False for any other cheat (out is then unspecified).
inline bool parse(const uint32_t *op, uint32_t n, Parsed &out) {
    out = Parsed{};
    uint32_t i = key_length(op, n);
    out.key.assign(op, op + i);
    if (i >= n || op[i] != kNever) return false;
    out.block_at = i++;
    while (i < n && op[i] != kEnd) {
        if (i + 3 > n || !is_code_store(op[i])) return false;
        Patch p;
        p.header = op[i];
        p.offset = op[i + 1];
        p.original = op[i + 2];
        for (const Patch &q : out.patches)
            if (same_address(p, q)) return false;
        out.patches.push_back(p);
        i += 3;
    }
    if (i >= n || out.patches.empty()) return false;
    out.block_end = ++i;

    std::vector<bool> written(out.patches.size(), false);
    while (i < n) {
        const uint32_t len = opcode_words(op + i, n - i);
        if (len == 0) return false;
        if (len == 3 && is_code_store(op[i])) {
            for (size_t k = 0; k < out.patches.size(); k++) {
                Patch &p = out.patches[k];
                if (p.header == op[i] && p.offset == op[i + 1]) {
                    p.hack = op[i + 2];
                    written[k] = true;
                }
            }
        }
        i += len;
    }
    for (bool w : written)
        if (!w) return false;
    return true;
}

// The cheat's opcodes for patches: block, then the hacks in the same order; key, when not 0,
// wraps the whole cheat.
inline std::vector<uint32_t> build(const std::vector<Patch> &patches, const std::vector<uint32_t> &key = {}) {
    std::vector<uint32_t> ops(key);
    ops.push_back(kNever);
    for (const Patch &p : patches) {
        ops.push_back(p.header);
        ops.push_back(p.offset);
        ops.push_back(p.original);
    }
    ops.push_back(kEnd);
    for (const Patch &p : patches) {
        ops.push_back(p.header);
        ops.push_back(p.offset);
        ops.push_back(p.hack);
    }
    if (!key.empty()) ops.push_back(kEnd);
    return ops;
}

// The "<name> - restore" cheat for players whose cheat tool does not read the block: plain
// stores of the originals, which put the game's code back when turned on once.
inline std::vector<uint32_t> restore_ops(const std::vector<Patch> &patches) {
    std::vector<uint32_t> ops;
    for (const Patch &p : patches) {
        ops.push_back(p.header);
        ops.push_back(p.offset);
        ops.push_back(p.original);
    }
    return ops;
}
inline bool is_restore_of(const std::vector<Patch> &patches, const uint32_t *op, uint32_t n) {
    const std::vector<uint32_t> want = restore_ops(patches);
    if (n != want.size()) return false;
    for (uint32_t i = 0; i < n; i++)
        if (op[i] != want[i]) return false;
    return true;
}

// Adds or replaces patches in to: an address already there takes the new hack and keeps its
// original. False, with to untouched, when an address is in both with a different original
// (the two cheats were made against different code).
inline bool merge(std::vector<Patch> &to, const std::vector<Patch> &from) {
    std::vector<Patch> out = to;
    for (const Patch &p : from) {
        bool found = false;
        for (Patch &q : out) {
            if (!same_address(p, q)) continue;
            if (q.original != p.original) return false;
            q.hack = p.hack;
            found = true;
        }
        if (!found) out.push_back(p);
    }
    to = out;
    return true;
}

}  // namespace breeze_core::codepatch
