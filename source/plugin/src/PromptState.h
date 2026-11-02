#pragma once
//
// ★★ THE PROMPT STATE FILE (1.3.0, 2026-09-14 — the user: "this is how we're going to do all our state
// and worn-device prompts from now on").
//
// WHY. Our 14 prompt blocks were Papyrus DECORATORS, and SkyrimNet refreshes its decorator pre-pass on
// its own cycle and returns EMPTY on a warm-up miss. Measured 2026-09-13: a plug went on at 22:42:18,
// the prompts at 22:42:18 and 22:42:22 still listed only the cuffs and the blindfold, the first prompt
// with the plug was 22:53:44 — and 10 of 14 decorators missed on one thoughts render. The LLM
// roleplayed a body it had not been told about.
//
// THE PATTERN (VRTouchEvents', VERIFIED LIVE 2026-09-13, report 45: 22 of 22 renders read the file,
// the reload 189 ms after the write, 0 served stale): the DLL writes ONE JSON file the instant state
// changes, atomically; the prompts read it with
//     read_json("VRTE_DDZaZ/prompt_state", random * 10000 + random * 100 + random)
// — the number is ignored by read_json but is part of SkyrimNet's callback-cache KEY, and `random` is
// never cached, so the read really runs on every render; read_json's own per-file cache then re-reads
// only when the file's mtime changed. The entry is matched on the SkyrimNet entity UUID = npc.UUID.
// The 14 decorators STAY registered: every prompt falls back to its decorator when the file has no
// entry for her (a cold start, a profile without this DLL), and third-party prompts keep working.
//
// File: Data/SKSE/Plugins/VRTE_DDZaZ/prompt_state.json
//   {"version":1,"npcs":[{"uuid":<u64>,"formId":<u32>,"name":"…",
//     "worn":"<the 0770 block>","worn_visible":"<the 0950 block>",
//     "gag":"…","blind":"…","arms":"…","legs":"…","all":"…","deaf":"…",   ("" = free)
//     "after":"…","after_visible":"…",                                     ("" = nothing left)
//     "ungag":"3|2|1|","unblind":…,"undeaf":…,"unbound_arms":…,"unbound_legs":…,"unbound_all":…}]}
// One entry per actor with something to say (tracked, an after-state, or a release countdown).
// Written ONLY when the text changed, and at once on an equip, a real removal, a pushed name and a load.
// Empty at kDataLoaded and every load boundary.
//
// ★★ build 1.2.7 (2026-10-29) THE CHANGE-DRIVEN REFRESH. Until 1.2.7 the 3 s poll rebuilt EVERY entry in one SKSE
// task - on SE the frame waits for it: 44-132 ms every 3 s with 31 tracked NPCs (a user's HitchHunter report,
// 2026-10-26). Now each entry is CACHED and rebuilt only when
//   (1) an event marked her (RequestRefresh / MarkDirty with her FormID),
//   (2) her text came DUE (WornDevices::PromptDue - a wear band, a strain / damp phase, an after-state third,
//       a release step), or her cheap signals moved (dead, DD's vibrating faction, her display name),
//   (3) she just LOADED. ★ The user (10-29): only NPCs who are loaded are rebuilt - a far-away NPC keeps her last
//       entry (and her factions) until she loads again.
// A pass rebuilds at most [performance] npcsperframe NPCs per SKSE task (the user: "no more than 2 NPC's scanned
// per frame"); the next batch is queued by our own runner thread only after the last one has RUN, so it lands in
// a later drain. ⛔ NOT by an AddTask from inside the task: SKSE's drain loops until its queue is empty with its lock
// held, so a task added from a task runs in the SAME drain - the same frame (Hooks_Threads.cpp:17-26).
// The file is assembled from the cache once the pass is done, and written only if its text changed.
//
#include <cstddef>
#include <cstdint>

namespace PromptState
{
    // kDataLoaded: resolve SkyrimNet's PublicFormIDToUUID (API v3+), write an empty file.
    void Install();

    // kPreLoadGame / kNewGame: nothing survives a load - the file goes back to empty, the cache is dropped.
    void Reset();

    // Any thread (a sink included - it never calls AddTask itself): mark her entry for a rebuild and run a pass.
    // fid 0 = mark nobody, just run a pass (the caller marked several with MarkDirty first).
    void RequestRefresh(const char* why, std::uint32_t fid);

    // Any thread: every entry is rebuilt on the next pass (a load).
    void RequestRefreshAll(const char* why);

    // Any thread: mark without running a pass - the caller follows with one RequestRefresh(why, 0).
    void MarkDirty(std::uint32_t fid);

    // The Controller's 3 s poll: a pass that rebuilds only who is marked, due, signalled or just loaded.
    void Poll();

    // The poll's other task (ReEvaluate / BlindTick / GagTick / StruggleTick over every tracked NPC): its time,
    // for the once-a-minute [PERF] line.
    void NoteTicks(std::uint64_t micros, std::size_t actors);
}
