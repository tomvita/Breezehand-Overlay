// What a cheat writes when it is turned off: a block that never runs, after the cheat's code.
// Copied from Breeze (core/off_block.hpp); keep the two the same.
//
//   [Move speed x2]
//   580F0000 0327D270              the cheat as it is: the chain to the player...
//   580F1000 000000A0
//   580F1000 00000020
//   400E0000 00000000 40400000     ...and the value it holds there (3.0)
//   A4EF0200 000002D4
//   C046E5E0                       if R14 != R14: never true, so the VM skips to the 20000000
//   400E0000 00000000 3FC00000     Off: 1.5
//   A4EF0200 000002D4                   back to the same place
//   20000000
//
// Turning the cheat off runs it once with the block in: everything before the block reads as
// the VM reads (loads, math; its stores are left out), so the registers hold what they hold
// when the block starts (here R15 = the player), then the block's stores are the writes.
// Every cheat VM skips the block, so it costs a running cheat nothing and a tool that does not
// know it sees a plain cheat.
//
// The block may hold loads, math and stores only (types 0, 4, 5, 6, 7, 9, A and C1 / C3); a
// cheat whose block holds anything else (a condition, a loop) has no off writes. A condition
// before the block is taken as true (a key held, a check that passes), as the trace does.
//
// The code-patch block (core/code_patch.hpp) is the same marker at the very start of a cheat
// holding the game's instructions; it is not an off block: Breeze puts those back only where
// the patch is still in the game. find() skips it.
//
// Header only, no dependencies past the standard library and code_patch.hpp: Breeze, the hosts
// and the PC tests include it as it is.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "code_patch.hpp"

namespace breeze_core::offblock {

using codepatch::kEnd;
using codepatch::kNever;

struct Regions {
    uint64_t main = 0, heap = 0, alias = 0, aslr = 0;
    uint64_t at(uint32_t m, uint64_t rel) const {
        switch (m) {
        case 0: return main + rel;
        case 1: return heap + rel;
        case 2: return alias + rel;
        case 3: return aslr + rel;
        default: return rel;  // 4: not relative
        }
    }
};

struct Write {
    uint64_t address = 0;
    uint32_t width = 0;  // 1, 2, 4 or 8
    uint64_t value = 0;
};

// The off block's place: op[at] is kNever, op[end - 1] its kEnd. False when the cheat has none.
inline bool find(const uint32_t *op, uint32_t n, uint32_t &at, uint32_t &end) {
    codepatch::Parsed cp;
    const bool code_patch = codepatch::parse(op, n, cp);
    for (uint32_t i = 0; i < n;) {
        const uint32_t len = codepatch::opcode_words(op + i, n - i);
        if (len == 0) return false;
        if (op[i] == kNever && !(code_patch && i == cp.block_at)) {
            for (uint32_t j = i + 1; j < n;) {
                if (op[j] == kEnd) {
                    at = i;
                    end = j + 1;
                    return j > i + 1;
                }
                const uint32_t l = codepatch::opcode_words(op + j, n - j);
                if (l == 0) return false;
                j += l;
            }
            return false;
        }
        i += len;
    }
    return false;
}
inline bool has(const uint32_t *op, uint32_t n) {
    uint32_t at = 0, end = 0;
    return find(op, n, at, end);
}

namespace detail {
inline uint64_t width_mask(uint32_t width) {
    return width >= 8 ? ~0ull : ((1ull << (8 * width)) - 1);
}
inline uint64_t math(uint32_t type, uint64_t a, uint64_t b, uint32_t width, bool &ok) {
    switch (type) {
    case 0: return a + b;
    case 1: return a - b;
    case 2: return a * b;
    case 3: return a << (b & 63);
    case 4: return a >> (b & 63);
    case 5: return a & b;
    case 6: return a | b;
    case 7: return ~a;
    case 8: return a ^ b;
    case 9: return a;
    case 10: case 11: case 12: case 13:  // Breeze's float math, by width
        if (width == 4) {
            float x, y, r;
            uint32_t xa = (uint32_t)a, xb = (uint32_t)b, out;
            std::memcpy(&x, &xa, 4);
            std::memcpy(&y, &xb, 4);
            r = type == 10 ? x + y : type == 11 ? x - y : type == 12 ? x * y : x / y;
            std::memcpy(&out, &r, 4);
            return out;
        }
        if (width == 8) {
            double x, y, r;
            uint64_t out;
            std::memcpy(&x, &a, 8);
            std::memcpy(&y, &b, 8);
            r = type == 10 ? x + y : type == 11 ? x - y : type == 12 ? x * y : x / y;
            std::memcpy(&out, &r, 8);
            return out;
        }
        return a;
    default:
        ok = false;
        return 0;
    }
}
}  // namespace detail

// The writes turning the cheat off makes, in order. read(address, void *out, uint32_t size) ->
// bool reads the game; static_reg(index, uint64_t &value) -> bool gives a static register
// (C3 reads one: pchost's roots); r1 is what the master cheat leaves in R1 (0 when unknown).
// False with why when the cheat has no off block, or a read fails (the chain is broken now: a
// scene with no player), or the block holds something this does not run. Nothing is written by
// this; the caller writes out.
template <class Read, class StaticReg>
bool plan(const uint32_t *op, uint32_t n, const Regions &rg, uint64_t r1, Read read, StaticReg static_reg,
          std::vector<Write> &out, std::string &why) {
    out.clear();
    uint32_t at = 0, end = 0;
    if (!find(op, n, at, end)) {
        why = "no off block";
        return false;
    }
    uint64_t reg[16] = {};
    uint64_t saved[16] = {};
    reg[1] = r1;
    auto load = [&](uint64_t address, uint32_t width, uint64_t &into) {
        if (width != 1 && width != 2 && width != 4 && width != 8) return true;  // the VM skips it too
        uint64_t v = 0;
        if (!read(address, &v, width)) return false;
        into = (into & ~detail::width_mask(width)) | v;  // the VM replaces the low bytes only
        return true;
    };
    auto fail = [&](const char *text, uint32_t i) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s (word %u, %08X)", text, i + 1, op[i]);
        why = buf;
        out.clear();
        return false;
    };
    const uint32_t body = at + 1, body_end = end - 1;
    for (uint32_t i = 0; i < body_end;) {
        if (i == at) {  // into the block: from here on its stores are the writes
            i = body;
            continue;
        }
        const uint32_t len = codepatch::opcode_words(op + i, n - i);
        if (len == 0) return fail("an opcode this cannot read", i);
        const bool in_block = i >= body;
        const uint32_t w = op[i];
        const uint32_t type = w >> 28;
        const uint32_t width = (w >> 24) & 0xF;
        auto vm_int = [&](uint32_t k) -> uint64_t {  // the value at word k: 1 word, 2 for width 8
            return width == 8 ? ((uint64_t)op[i + k] << 32) | op[i + k + 1] : op[i + k];
        };
        switch (type) {
        case 0x0: {  // 0TMR00AA AAAAAAAA V(V): [M + a + Rr] = V
            if (in_block) {
                const uint64_t rel = ((uint64_t)(w & 0xFF) << 32) | op[i + 1];
                out.push_back({rg.at((w >> 20) & 0xF, rel + reg[(w >> 16) & 0xF]), width,
                               vm_int(2) & detail::width_mask(width)});
            }
            break;
        }
        case 0x4:  // 400R0000 VVVVVVVV VVVVVVVV
            reg[(w >> 16) & 0xF] = ((uint64_t)op[i + 1] << 32) | op[i + 2];
            break;
        case 0x5: {  // 5TMRIrAA AAAAAAAA
            const uint32_t m = (w >> 20) & 0xF, r = (w >> 16) & 0xF, from = (w >> 12) & 0xF, o = (w >> 8) & 0xF;
            const uint64_t rel = ((uint64_t)(w & 0xFF) << 32) | op[i + 1];
            const uint64_t src = from == 1 ? reg[r] + rel
                               : from == 2 ? reg[o] + rel
                               : from == 3 ? rg.at(m, reg[o] + rel)
                                           : rg.at(m, rel);
            if (!load(src, width, reg[r])) return fail("a load that cannot be read now", i);
            break;
        }
        case 0x6: {  // 6T0RIor0 VVVVVVVV VVVVVVVV: [Rr (+ Ro)] = V
            const uint32_t r = (w >> 16) & 0xF;
            uint64_t address = reg[r];
            if ((w >> 8) & 0xF) address += reg[(w >> 4) & 0xF];
            if (in_block) out.push_back({address, width, (((uint64_t)op[i + 1] << 32) | op[i + 2]) & detail::width_mask(width)});
            if ((w >> 12) & 0xF) reg[r] += width;
            break;
        }
        case 0x7: {  // 7T0RC000 VVVVVVVV
            const uint32_t r = (w >> 16) & 0xF, t = (w >> 12) & 0xF;
            if (t > 4) break;  // the VM does only these here
            bool ok = true;
            reg[r] = detail::math(t, reg[r], op[i + 1], width, ok) & detail::width_mask(width ? width : 8);
            break;
        }
        case 0x9: {  // 9TCRSIs0 (V(V))
            const uint32_t t = (w >> 20) & 0xF, d = (w >> 16) & 0xF, s = (w >> 12) & 0xF;
            const bool imm = ((w >> 8) & 0xF) != 0;
            const uint64_t b = imm ? vm_int(1) : reg[(w >> 4) & 0xF];
            bool ok = true;
            const uint64_t v = detail::math(t, reg[s], b, width, ok);
            if (!ok) return fail("math this does not know", i);
            reg[d] = v & detail::width_mask(width ? width : 8);
            break;
        }
        case 0xA: {  // ATSRIOxa (aaaaaaaa): [address] = Rs
            const uint32_t s = (w >> 20) & 0xF, r = (w >> 16) & 0xF, ofs = (w >> 8) & 0xF, x = (w >> 4) & 0xF;
            const uint64_t a36 = ((uint64_t)(w & 0xF) << 32) | (len > 1 ? op[i + 1] : 0);
            uint64_t address = reg[r];
            switch (ofs) {
            case 0: break;
            case 1: address += reg[x]; break;
            case 2: address += a36; break;
            case 3: address = rg.at(x, reg[r]); break;
            case 4: address = rg.at(x, a36); break;
            case 5: address = rg.at(x, reg[r] + a36); break;
            default: break;
            }
            if (in_block) out.push_back({address, width, reg[s] & detail::width_mask(width)});
            if ((w >> 12) & 0xF) reg[r] += width;
            break;
        }
        case 0xC: {
            const uint32_t sub = (w >> 24) & 0xF;
            if (sub == 1) {  // C10D0Sx0: save / restore one register
                const uint32_t d = (w >> 16) & 0xF, s = (w >> 8) & 0xF, x = (w >> 4) & 0xF;
                if (x == 0) reg[d] = saved[s];
                else if (x == 1) saved[d] = reg[s];
                else if (x == 2) saved[d] = 0;
                else reg[d] = 0;
            } else if (sub == 3) {  // C3000XXx: static register
                const uint32_t idx = (w >> 4) & 0xFF, r = w & 0xF;
                if (idx < 0x80) {
                    uint64_t v = 0;
                    if (!static_reg(idx, v)) return fail("a static register this cannot read", i);
                    reg[r] = v;
                }
            } else if (in_block) {
                return fail("a condition in the off block", i);
            }
            // before the block: a condition (C0, C4 key) is taken as true; C2 is not followed
            break;
        }
        case 0x1: case 0x2: case 0x8:  // conditions before the block: taken as true
            if (in_block) return fail("a condition in the off block", i);
            break;
        case 0x3:
            return fail("a loop", i);
        case 0xF:  // pause / resume / log
            break;
        default:
            return fail("an opcode this does not run", i);
        }
        i += len;
    }
    if (out.empty()) {
        why = "the off block writes nothing";
        return false;
    }
    return true;
}

// Without static registers (every C3 read fails).
template <class Read>
bool plan(const uint32_t *op, uint32_t n, const Regions &rg, uint64_t r1, Read read, std::vector<Write> &out,
          std::string &why) {
    return plan(op, n, rg, r1, read, [](uint32_t, uint64_t &) { return false; }, out, why);
}

// ops with an off block holding block (its stores) appended.
inline std::vector<uint32_t> append(std::vector<uint32_t> ops, const std::vector<uint32_t> &block) {
    ops.push_back(kNever);
    ops.insert(ops.end(), block.begin(), block.end());
    ops.push_back(kEnd);
    return ops;
}

// Everything turning a cheat off puts back, for a host whose cheat VM does not: a code patch's
// instructions where the patch is still in the game (core/code_patch.hpp), then the off block's
// writes. write(address, const void *data, uint32_t size) -> bool. How many writes were made;
// note says what happened ("" when the cheat has neither).
template <class Read, class WriteFn, class StaticReg>
uint32_t restore(const uint32_t *op, uint32_t n, const Regions &rg, uint64_t r1, Read read, WriteFn write,
                 StaticReg static_reg, std::string &note) {
    note.clear();
    uint32_t written = 0;
    codepatch::Parsed cp;
    if (codepatch::parse(op, n, cp)) {
        uint32_t back = 0;
        for (const auto &p : cp.patches) {
            const bool by_r1 = codepatch::uses_r1(p);
            if (p.hack == p.original || (by_r1 && r1 == 0)) continue;
            const uint64_t address = rg.main + codepatch::rel_address(p) + (by_r1 ? r1 : 0);
            uint32_t now = 0;
            if (!read(address, &now, 4) || now != p.hack) continue;  // not ours there: left alone
            if (write(address, &p.original, 4)) back++;
        }
        written += back;
        if (back) note = std::to_string(back) + (back == 1 ? " original instruction back" : " original instructions back");
    }
    if (has(op, n)) {
        std::vector<Write> writes;
        std::string why;
        if (plan(op, n, rg, r1, read, static_reg, writes, why)) {
            uint32_t done = 0;
            for (const auto &wr : writes)
                if (write(wr.address, &wr.value, wr.width)) done++;  // little endian: the low bytes
            written += done;
            note += (note.empty() ? "" : "; ") + std::string("off value") + (done == 1 ? "" : "s") + " written";
        } else {
            note += (note.empty() ? "" : "; ") + std::string("off value not written: ") + why;
        }
    }
    return written;
}
template <class Read, class WriteFn>
uint32_t restore(const uint32_t *op, uint32_t n, const Regions &rg, uint64_t r1, Read read, WriteFn write,
                 std::string &note) {
    return restore(op, n, rg, r1, read, write, [](uint32_t, uint64_t &) { return false; }, note);
}

}  // namespace breeze_core::offblock
