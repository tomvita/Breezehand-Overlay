/* Copied from Breeze (source/dmntcht.c); keep the two the same. */
/*
 * Copyright (c) Atmosphère-NX
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms and conditions of the GNU General Public License,
 * version 2, as published by the Free Software Foundation.
 *
 * This program is distributed in the hope it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#define NX_SERVICE_ASSUME_NON_DOMAIN
#include "service_guard.h"
#include "dmntcht.h"
#include "cheat_words.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Service g_dmntchtSrv;

NX_GENERATE_SERVICE_GUARD(dmntcht);

Result _dmntchtInitialize(void) {
    return smGetService(&g_dmntchtSrv, "dmnt:cht");
}

void _dmntchtCleanup(void) {
    serviceClose(&g_dmntchtSrv);
}

Service* dmntchtGetServiceSession(void) {
    return &g_dmntchtSrv;
}

Result dmntchtHasCheatProcess(bool *out) {
    u8 tmp;
    Result rc = serviceDispatchOut(&g_dmntchtSrv, 65000, tmp);
    if (R_SUCCEEDED(rc) && out) *out = tmp & 1;
    return rc;
}

Result dmntchtGetCheatProcessEvent(Event *event) {
    Handle evt_handle;
    Result rc = serviceDispatch(&g_dmntchtSrv, 65001,
        .out_handle_attrs = { SfOutHandleAttr_HipcCopy },
        .out_handles = &evt_handle,
    );

    if (R_SUCCEEDED(rc)) {
        eventLoadRemote(event, evt_handle, true);
    }

    return rc;
}

Result dmntchtGetCheatProcessMetadata(DmntCheatProcessMetadata *out_metadata) {
    return serviceDispatchOut(&g_dmntchtSrv, 65002, *out_metadata);
}

static Result _dmntchtCmdVoid(Service* srv, u32 cmd_id) {
    return serviceDispatch(srv, cmd_id);
}

Result dmntchtForceOpenCheatProcess(void) {
    return _dmntchtCmdVoid(&g_dmntchtSrv, 65003);
}

Result dmntchtPauseCheatProcess(void) {
    return _dmntchtCmdVoid(&g_dmntchtSrv, 65004);
}

Result dmntchtResumeCheatProcess(void) {
    return _dmntchtCmdVoid(&g_dmntchtSrv, 65005);
}

Result dmntchtForceCloseCheatProcess(void) {
    return _dmntchtCmdVoid(&g_dmntchtSrv, 65006);
}

static Result _dmntchtGetCount(u64 *out_count, u32 cmd_id) {
    return serviceDispatchOut(&g_dmntchtSrv, cmd_id, *out_count);
}

static Result _dmntchtGetEntries(void *buffer, u64 buffer_size, u64 offset, u64 *out_count, u32 cmd_id) {
    return serviceDispatchInOut(&g_dmntchtSrv, cmd_id, offset, *out_count,
        .buffer_attrs = { SfBufferAttr_Out | SfBufferAttr_HipcMapAlias },
        .buffers = { { buffer, buffer_size } },
    );
}

static Result _dmntchtCmdInU32NoOut(u32 in, u32 cmd_id) {
    return serviceDispatchIn(&g_dmntchtSrv, cmd_id, in);
}

Result dmntchtGetCheatProcessMappingCount(u64 *out_count) {
    return _dmntchtGetCount(out_count, 65100);
}

Result dmntchtGetCheatProcessMappings(MemoryInfo *buffer, u64 max_count, u64 offset, u64 *out_count) {
    return _dmntchtGetEntries(buffer, sizeof(*buffer) * max_count, offset, out_count, 65101);
}

Result dmntchtReadCheatProcessMemory(u64 address, void *buffer, size_t size) {
    const struct {
        u64 address;
        u64 size;
    } in = { address, size };
    return serviceDispatchIn(&g_dmntchtSrv, 65102, in,
        .buffer_attrs = { SfBufferAttr_Out | SfBufferAttr_HipcMapAlias },
        .buffers = { { buffer, size } },
    );
}

Result dmntchtWriteCheatProcessMemory(u64 address, const void *buffer, size_t size) {
    const struct {
        u64 address;
        u64 size;
    } in = { address, size };
    return serviceDispatchIn(&g_dmntchtSrv, 65103, in,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias },
        .buffers = { { buffer, size } },
    );
}

Result dmntchtQueryCheatProcessMemory(MemoryInfo *mem_info, u64 address){
    return serviceDispatchInOut(&g_dmntchtSrv, 65104, address, *mem_info);
}

/*
 * An ASM hook cheat is stored as "write the original instruction, write the
 * branch over it, write the cave".  Run in that order it has two faults,
 * because the game keeps running while dmnt's cheat VM writes:
 *   - on the first pass the branch is live before the cave it leads to exists;
 *   - on every pass the hook site holds the original instruction again until
 *     the next opcode puts the branch back.
 *
 * So the cheat is handed to dmnt in another order -- the original kept as data
 * in a block that never runs, then the cave, then the branch -- and turned back
 * when it is read.  Everything in Breeze, and every cheat file, keeps the
 * stored layout; only what dmnt runs differs.
 *
 *   stored:  04000000 hook orig | 04000000 hook branch | cave...
 *   run:     C046F5F0 | 04000000 hook orig | 20000000 | cave... | 04000000 hook branch
 *
 * A key conditional around the whole cheat (8kkkkkkk ... 20000000) stays
 * around the whole of it.  A cheat is only reordered when the hook is in
 * executable memory and everything after the two hook stores is plain stores
 * and register loads, which is what Add ASM writes; anything else runs as
 * stored.
 */
#define ASM_NEVER 0xC046F5F0u  /* if R15 != R15 */
#define COND_END 0x20000000u
#define CHEAT_MAX_OPCODES 0x100

/* A 4-byte static store, main relative, no offset register.  The low byte holds address bits 32-39. */
static bool _asmIsHookStore(const u32 *op) {
    return (op[0] & 0xFFFFFF00u) == 0x04000000u;
}

static bool _asmSameHook(const u32 *a, const u32 *b) {
    return a[0] == b[0] && a[1] == b[1];
}

static bool _asmHookIsCode(const u32 *store) {
    DmntCheatProcessMetadata meta;
    MemoryInfo info;
    if (R_FAILED(dmntchtGetCheatProcessMetadata(&meta))) return false;
    const u64 address = meta.main_nso_extents.base + ((u64)(store[0] & 0xFF) << 32) + store[1];
    if (R_FAILED(dmntchtQueryCheatProcessMemory(&info, address))) return false;
    return (info.perm & Perm_X) != 0;
}

/* Stored layout -> run layout.  Returns false, with out untouched, for a cheat that runs as stored. */
static bool _asmToRunOrder(const DmntCheatDefinition *in, DmntCheatDefinition *out) {
    const u32 *op = in->opcodes;
    const u32 n = in->num_opcodes;
    const u32 key = (n > 0 && (op[0] >> 28) == 0x8) ? 1 : 0;
    if (n > CHEAT_MAX_OPCODES - 2 || n < key * 2 + 6) return false;
    if (key && op[n - 1] != COND_END) return false;
    const u32 *orig = op + key;
    const u32 *hook = op + key + 3;
    if (!_asmIsHookStore(orig) || !_asmSameHook(orig, hook)) return false;

    /* The rest must be static stores and register loads, none of them to the hook:
       a later write to the hook has to stay later, and a conditional would end up
       around the branch. */
    const u32 body = key + 6;
    const u32 body_end = n - key;
    u32 i = body;
    while (i < body_end) {
        const u32 type = op[i] >> 28;
        u32 len;
        if (type == 0x0) {
            const u32 width = (op[i] >> 24) & 0xF;
            if (width != 1 && width != 2 && width != 4 && width != 8) return false;
            len = (width == 8) ? 4 : 3;
            if (i + 1 < body_end && _asmSameHook(op + i, orig)) return false;
        } else if (type == 0x4) {
            len = 3;
        } else {
            return false;
        }
        if (i + len > body_end) return false;
        i += len;
    }
    if (!_asmHookIsCode(orig)) return false;

    *out = *in;
    u32 *w = out->opcodes;
    u32 k = 0;
    if (key) w[k++] = op[0];
    w[k++] = ASM_NEVER;
    memcpy(w + k, orig, 3 * sizeof(u32));
    k += 3;
    w[k++] = COND_END;
    memcpy(w + k, op + body, (body_end - body) * sizeof(u32));
    k += body_end - body;
    memcpy(w + k, hook, 3 * sizeof(u32));
    k += 3;
    if (key) w[k++] = COND_END;
    out->num_opcodes = k;
    return true;
}

/* Run layout -> stored layout, in place.  Anything not in the run layout is left as it is. */
static void _asmToStoredOrder(DmntCheatDefinition *def) {
    u32 *op = def->opcodes;
    const u32 n = def->num_opcodes;
    const u32 key = (n > 0 && (op[0] >> 28) == 0x8) ? 1 : 0;
    if (n > CHEAT_MAX_OPCODES || n < key * 2 + 8) return;
    if (op[key] != ASM_NEVER || !_asmIsHookStore(op + key + 1) || op[key + 4] != COND_END) return;
    if (key && op[n - 1] != COND_END) return;
    const u32 hook_at = n - key - 3;
    if (!_asmSameHook(op + hook_at, op + key + 1)) return;

    u32 stored[CHEAT_MAX_OPCODES];
    u32 k = 0;
    if (key) stored[k++] = op[0];
    memcpy(stored + k, op + key + 1, 3 * sizeof(u32));
    k += 3;
    memcpy(stored + k, op + hook_at, 3 * sizeof(u32));
    k += 3;
    memcpy(stored + k, op + key + 5, (hook_at - (key + 5)) * sizeof(u32));
    k += hook_at - (key + 5);
    if (key) stored[k++] = COND_END;
    memcpy(op, stored, k * sizeof(u32));
    def->num_opcodes = k;
}

u32 dmntchtRunOpcodeCount(const DmntCheatDefinition *cheat_def) {
    DmntCheatDefinition run;
    return _asmToRunOrder(cheat_def, &run) ? run.num_opcodes : cheat_def->num_opcodes;
}

Result dmntchtGetCheatCount(u64 *out_count) {
    return _dmntchtGetCount(out_count, 65200);
}

Result dmntchtGetCheats(DmntCheatEntry *buffer, u64 max_count, u64 offset, u64 *out_count) {
    Result rc = _dmntchtGetEntries(buffer, sizeof(*buffer) * max_count, offset, out_count, 65201);
    if (R_SUCCEEDED(rc)) {
        for (u64 i = 0; i < *out_count && i < max_count; i++) _asmToStoredOrder(&buffer[i].definition);
    }
    return rc;
}

Result dmntchtGetCheatById(DmntCheatEntry *out, u32 cheat_id) {
    Result rc = serviceDispatchIn(&g_dmntchtSrv, 65202, cheat_id,
        .buffer_attrs = { SfBufferAttr_Out | SfBufferAttr_HipcMapAlias | SfBufferAttr_FixedSize },
        .buffers = { { out, sizeof(*out) } },
    );
    if (R_SUCCEEDED(rc)) _asmToStoredOrder(&out->definition);
    return rc;
}

/*
 * A cheat dmnt cannot run is not turned on (core/cheat_words.h): dmnt runs all
 * the cheats as one program and ends the pass at the first word it does not
 * know, so the cheats after a bad one silently stop, and an else with no
 * condition open aborts dmnt. It stays in the list, off, and is named here for
 * whoever turned it on to show (dmntchtTakeRefused).
 */
static char g_refused[0xC0];
static u32 g_refused_count;

static void _refuse(const DmntCheatDefinition *def, int result, u32 at) {
    if (g_refused_count++ == 0)
        snprintf(g_refused, sizeof(g_refused), "%.*s: word %u (%08X) %s", (int)strnlen(def->readable_name, sizeof(def->readable_name)),
                 def->readable_name, at + 1, def->opcodes[at], breeze_cheat_why(result));
}

/* A cheat that is on leaves a condition open, on purpose: the cheats after it may hold its else. */
static bool _someCheatLeavesBlockOpen(void) {
    u64 count = 0, got = 0;
    bool open = false;
    if (R_FAILED(dmntchtGetCheatCount(&count)) || count == 0) return false;
    DmntCheatEntry *list = (DmntCheatEntry *)malloc(count * sizeof(DmntCheatEntry));
    if (list == NULL) return false;
    if (R_SUCCEEDED(_dmntchtGetEntries(list, sizeof(*list) * count, 0, &got, 65201))) {
        for (u64 i = 0; i < got && i < count && !open; i++) {
            u32 depth = 0, at = 0;
            if (list[i].enabled && breeze_cheat_check(list[i].definition.opcodes, list[i].definition.num_opcodes, &depth, &at) == BREEZE_CHEAT_OK)
                open = depth > 0;
        }
    }
    free(list);
    return open;
}

static bool _canRun(const DmntCheatDefinition *def) {
    u32 depth = 0, at = 0;
    if (def->num_opcodes > CHEAT_MAX_OPCODES) return true; /* dmnt's to refuse */
    int result = breeze_cheat_check(def->opcodes, def->num_opcodes, &depth, &at);
    if (result == BREEZE_CHEAT_ELSE && _someCheatLeavesBlockOpen()) {
        depth = CHEAT_MAX_OPCODES;
        result = breeze_cheat_check(def->opcodes, def->num_opcodes, &depth, &at);
    }
    if (result == BREEZE_CHEAT_OK) return true;
    _refuse(def, result, at);
    return false;
}

bool dmntchtTakeRefused(char *text, size_t size) {
    if (g_refused_count == 0) return false;
    if (g_refused_count > 1)
        snprintf(text, size, "%u cheats can't run. %s", g_refused_count, g_refused);
    else
        snprintf(text, size, "Can't run. %s", g_refused);
    g_refused_count = 0;
    return true;
}

Result dmntchtToggleCheat(u32 cheat_id) {
    DmntCheatEntry entry;
    if (R_SUCCEEDED(dmntchtGetCheatById(&entry, cheat_id)) && !entry.enabled && !_canRun(&entry.definition))
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    return _dmntchtCmdInU32NoOut(cheat_id, 65203);
}

Result dmntchtAddCheat(DmntCheatDefinition *cheat_def, bool enabled, u32 *out_cheat_id) {
    const u8 in = enabled && _canRun(cheat_def); /* one that can't run is added off */
    DmntCheatDefinition run;
    if (_asmToRunOrder(cheat_def, &run)) cheat_def = &run;
    return serviceDispatchInOut(&g_dmntchtSrv, 65204, in, *out_cheat_id,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias | SfBufferAttr_FixedSize },
        .buffers = { { cheat_def, sizeof(*cheat_def) } },
    );
}

Result dmntchtRemoveCheat(u32 cheat_id) {
    return _dmntchtCmdInU32NoOut(cheat_id, 65205);
}

Result dmntchtReadStaticRegister(u64 *out, u8 which) {
    return serviceDispatchInOut(&g_dmntchtSrv, 65206, which, *out);
}

Result dmntchtWriteStaticRegister(u8 which, u64 value) {
    const struct {
        u64 which;
        u64 value;
    } in = { which, value };

    return serviceDispatchIn(&g_dmntchtSrv, 65207, in);
}

Result dmntchtResetStaticRegisters() {
    return _dmntchtCmdVoid(&g_dmntchtSrv, 65208);
}

Result dmntchtSetMasterCheat(DmntCheatDefinition *cheat_def)  {
    DmntCheatDefinition run;
    (void)_canRun(cheat_def); /* only named: left out, a save would lose the game's master code */
    if (_asmToRunOrder(cheat_def, &run)) cheat_def = &run;
    return serviceDispatch(&g_dmntchtSrv, 65209,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias | SfBufferAttr_FixedSize },
        .buffers = { { cheat_def, sizeof(*cheat_def) } },
    );
}

Result dmntchtMemoryBreakpoint(DmntBreakpointSetting in, DmntBreakpointResult *out) {
    u64 address = in.address | (u64) in.token << 56;
    size_t size = sizeof(DmntBreakpointResult);
    return dmntchtReadCheatProcessMemory(address,  out, size);
    //serviceDispatchInOut(&g_dmntchtSrv, 65210, in, *out); 
}

Result dmntchtGetFrozenAddressCount(u64 *out_count) {
    return _dmntchtGetCount(out_count, 65300);
}

Result dmntchtGetFrozenAddresses(DmntFrozenAddressEntry *buffer, u64 max_count, u64 offset, u64 *out_count) {
    return _dmntchtGetEntries(buffer, sizeof(*buffer) * max_count, offset, out_count, 65301);
}

Result dmntchtGetFrozenAddress(DmntFrozenAddressEntry *out, u64 address) {
    return serviceDispatchInOut(&g_dmntchtSrv, 65302, address, *out);
}

Result dmntchtEnableFrozenAddress(u64 address, u64 width, u64 *out_value) {
    const struct {
        u64 address;
        u64 width;
    } in = { address, width };
    return serviceDispatchInOut(&g_dmntchtSrv, 65303, in, *out_value);
}

Result dmntchtDisableFrozenAddress(u64 address) {
    return serviceDispatchIn(&g_dmntchtSrv, 65304, address);
}

Result dmntchtGetGen2WatchData(void *buffer, size_t size) {
    return serviceDispatch(&g_dmntchtSrv, 65400,
        .buffer_attrs = { SfBufferAttr_Out | SfBufferAttr_HipcMapAlias },
        .buffers = { { buffer, size } },
    );
}

Result dmntchtSetGen2WatchData(const void *buffer, size_t size) {
    return serviceDispatch(&g_dmntchtSrv, 65401,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias },
        .buffers = { { buffer, size } },
    );
}

Result dmntchtGetHostJobs(u64 *out_mask) {
    // Asked on a session of its own. Atmosphere's dmnt does not know the
    // command, and its server closes the session an unknown command arrives
    // on: sent on Breeze's own session, every dmnt:cht call after it failed
    // with 0xF601 (session closed) until Breeze was restarted - measured on a
    // console, Nov 14 2026. A refused extra session (dmnt allows two) reads
    // as "no host jobs", which is right for a console.
    Service probe;
    Result rc = smGetService(&probe, "dmnt:cht");
    if (R_FAILED(rc)) return rc;
    rc = serviceDispatchOut(&probe, 65500, *out_mask);
    serviceClose(&probe);
    return rc;
}

Result dmntchtProbeGen2WatchData(void *buffer, size_t size) {
    // On a session of its own, as dmntchtGetHostJobs: stock dmnt closes the
    // session an unknown command arrives on.
    Service probe;
    Result rc = smGetService(&probe, "dmnt:cht");
    if (R_FAILED(rc)) return rc;
    rc = serviceDispatch(&probe, 65400,
        .buffer_attrs = { SfBufferAttr_Out | SfBufferAttr_HipcMapAlias },
        .buffers = { { buffer, size } },
    );
    serviceClose(&probe);
    return rc;
}

Result dmntchtRunHostJob(u32 job, const char *args, char *message, size_t message_size) {
    if (args == NULL) args = "";
    if (message_size != 0) message[0] = 0;
    Result rc = serviceDispatchIn(&g_dmntchtSrv, 65501, job,
        .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias,
                          SfBufferAttr_Out | SfBufferAttr_HipcMapAlias },
        .buffers = { { args, strlen(args) + 1 }, { message, message_size } },
    );
    if (message_size != 0) message[message_size - 1] = 0;
    return rc;
}
