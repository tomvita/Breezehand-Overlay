/* Copied from Breeze (core/cheat_words.h); keep the two the same. */
/* How long each cheat VM opcode is, and whether the VM can run a cheat at all. The one table every
 * reader of cheat words uses (code_patch.hpp, breeze_cheats.cpp, codedump.cpp, rebase.cpp,
 * dmntcht.c); studio/code_patch.py is its Python twin. C and C++, header only.
 *
 * dmnt runs every enabled cheat as one program and ends the pass at the first word it does not
 * know, so one bad cheat silently stops all the cheats after it; and an "else" (21000000) with no
 * block open aborts dmnt itself. The hosts leave such a cheat out and name it instead. */
#pragma once

#include <stdint.h>

/* How many words the opcode at op takes, as the cheat VM decodes it; 0 for one the VM does not
 * know or that runs past the end. */
static inline uint32_t breeze_cheat_words(const uint32_t *op, uint32_t left) {
    uint32_t w, type, width, sub, len = 1;
    if (left == 0) return 0;
    w = op[0];
    type = w >> 28;
    width = (w >> 24) & 0xF;
    sub = (w >> 8) & 0xF;
    switch (type) {
    case 0x0:                                                      /* 0TMR00AA AAAAAAAA V(V) */
    case 0x1: len = width == 8 ? 4 : 3; break;                     /* 1TMC00AA AAAAAAAA V(V) */
    case 0x2: len = 1; break;                                      /* 20000000 / 21000000 */
    case 0x3: len = width == 0 ? 2 : 1; break;                     /* 300R0000 VVVVVVVV / 310R0000 */
    case 0x4: len = 3; break;                                      /* 400R0000 VVVVVVVV VVVVVVVV */
    case 0x5: len = 2; break;                                      /* 5TMRI0AA AAAAAAAA */
    case 0x6: len = 3; break;                                      /* 6T0RIor0 VVVVVVVV VVVVVVVV */
    case 0x7: len = 2; break;                                      /* 7T0RC000 VVVVVVVV */
    case 0x8: len = 1; break;                                      /* 8kkkkkkk */
    case 0x9: len = sub == 0 ? 1 : (width == 8 ? 3 : 2); break;    /* 9TCRSIs0 (V(V)) */
    case 0xA: len = (sub == 2 || sub == 4 || sub == 5) ? 2 : 1; break; /* ATSRIOxa (aaaaaaaa) */
    case 0xC:
        if (width == 0) {                                          /* C0TcSX## */
            if (sub == 4) len = ((w >> 20) & 0xF) == 8 ? 3 : 2;
            else len = (sub == 0 || sub == 2) ? 2 : 1;
        } else if (width <= 3) {                                   /* C1 / C2 / C3 */
            len = 1;
        } else if (width == 4) {                                   /* C4 extended keypress */
            len = 3;
        } else {
            return 0;
        }
        break;
    case 0xF:
        if (width != 0xF) return 0;
        switch ((w >> 20) & 0xF) {
        case 0x0:                                                  /* FF0 / FF1 pause, resume */
        case 0x1: len = 1; break;
        case 0xF: len = (sub == 0 || sub == 2) ? 2 : 1; break;     /* FFFTIX## */
        default: return 0;
        }
        break;
    default:
        return 0;
    }
    return len <= left ? len : 0;
}

enum {
    BREEZE_CHEAT_OK = 0,
    BREEZE_CHEAT_UNKNOWN = 1, /* a word no cheat VM knows */
    BREEZE_CHEAT_CUT = 2,     /* the last opcode has too few words: it would eat the next cheat's */
    BREEZE_CHEAT_ELSE = 3,    /* an else with no block open: dmnt aborts when it runs it */
};

/* Whether the VM can run this cheat. *depth: the condition blocks open before it, and after it on
 * return (a cheat may leave one open on purpose: a master code that gates the cheats after it).
 * *at: the word that is wrong. */
static inline int breeze_cheat_check(const uint32_t *op, uint32_t n, uint32_t *depth, uint32_t *at) {
    uint32_t i = 0, d = *depth;
    while (i < n) {
        const uint32_t w = op[i], type = w >> 28, two = w >> 24;
        const uint32_t len = breeze_cheat_words(op + i, n - i);
        *at = i;
        if (len == 0) {
            /* long enough with more words behind it: known, only cut short */
            uint32_t pad[4] = {w, 0, 0, 0};
            return breeze_cheat_words(pad, 4) ? BREEZE_CHEAT_CUT : BREEZE_CHEAT_UNKNOWN;
        }
        if (type == 0x1 || type == 0x8 || two == 0xC0 || two == 0xC4) {
            d++;
        } else if (type == 0x2) {
            if ((two & 0xF) == 1) {
                if (d == 0) return BREEZE_CHEAT_ELSE;
            } else if (d > 0) {
                d--;
            }
        }
        i += len;
    }
    *depth = d;
    return BREEZE_CHEAT_OK;
}

static inline const char *breeze_cheat_why(int result) {
    switch (result) {
    case BREEZE_CHEAT_UNKNOWN: return "is no cheat VM opcode";
    case BREEZE_CHEAT_CUT: return "has words missing after it";
    case BREEZE_CHEAT_ELSE: return "is an else with no condition open";
    default: return "";
    }
}
