#include "PCH.h"
#include "PromptState.h"
#include "WornDevices.h"
#include "TaskRelay.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// The writer shape is VRTouchEvents' PromptState.cpp (VR-verified 2026-09-13, report 45), with the
// entry widened from one number to the whole prompt content.
#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#    define NOMINMAX
#endif
#include <windows.h>

namespace logger = SKSE::log;

namespace
{
    // SkyrimNet API v3+: FormID -> the entity UUID a template sees as npc.UUID. 0 = not known yet.
    std::uint64_t (*PublicFormIDToUUID)(std::uint32_t) = nullptr;

    std::mutex                              g_mtx;
    std::map<std::uint32_t, std::uint64_t>  g_uuid;      // FormID -> resolved UUID (0 = retry)
    std::string                             g_lastText;  // what is on disk now
    // build 1.2.7: bumped by Reset (under g_mtx). Work composed before a load boundary never reaches the file.
    std::atomic<std::uint32_t>              g_gen{ 0 };
    std::mutex                              g_fileMtx;   // one writer of the temp file at a time (Reset vs a pass)
    std::atomic<std::uint64_t>              g_pfWrites{ 0 };

    // Relative to the game's working directory, so MO2's virtual filesystem resolves it exactly like
    // SkyrimNet's read_json does ("Data\SKSE\Plugins\<mod>\<file>.json").
    const std::filesystem::path kDir  = std::filesystem::path("Data") / "SKSE" / "Plugins" / "VRTE_DDZaZ";
    const std::filesystem::path kFile = kDir / "prompt_state.json";
    const std::filesystem::path kTmp  = kDir / "prompt_state.json.tmp";

    // ★ 1.1.9 (2026-09-24) THE FILE IS ALWAYS UTF-8 - a user's SkyrimNet rejected the WHOLE file.
    //
    // Skyrim hands us names in its 8-bit codepage, NOT UTF-8. DD Expansion's zadx_HR_PlugPonyTail02 is
    // 'Plug (Tail) ("V\xF6r")' - ONE byte F6 for the o-umlaut (cp1252; in UTF-8 it is C3 B6). The old
    // escaper copied every byte >= 0x80 through untouched, so the file carried a lone F6, and SkyrimNet's
    // read_json threw parse_error.101 "ill-formed UTF-8 byte" on EVERY read (JsonFileDecorators.cpp:154,
    // reported 2026-09-24, SSE). A failed parse is the whole file: every NPC lost gag / blind / bound /
    // worn awareness, and the player's worn devices, for as long as that plug was worn.
    //
    // ⛔ THE RULE: every byte this writer emits is valid UTF-8, whatever a mod author typed.
    //   - a sequence that is ALREADY valid UTF-8 passes untouched (translations, future literals);
    //   - a run of bytes that is not is the game's own 8-bit text: converted through the Windows ANSI
    //     codepage (1252 on a Western install turns F6 into U+00F6; 1251 keeps a Cyrillic name right);
    //   - whatever still cannot convert becomes U+FFFD, so the file ALWAYS parses.
    // Per SEQUENCE, never per string: a name can be half UTF-8 and half cp1252, and converting the whole
    // string would garble the half that was already right.
    // ⚠ Converted ONLY here, at the door out. Inside the Base a name stays the game's own bytes - the
    // clothing gate's needles and every name comparison match against those. Do not "fix" it upstream.
    // ⚠ The same copied escaper lives in VRTouchEvents' PromptState.cpp and VRCD's Options.cpp - their
    // agents were told (Report/VRTouchEvents Module/DDAB_to_*_Notice_2026-09-24_JsonEscape_UTF8.md).

    // Length of the valid UTF-8 sequence at p (RFC 3629: no overlongs, no surrogates, nothing above
    // U+10FFFF - exactly what nlohmann::json, SkyrimNet's parser, enforces). 0 = not a valid sequence.
    std::size_t Utf8SeqLen(const unsigned char* p, std::size_t n)
    {
        const unsigned char c    = p[0];
        const auto          cont = [&](std::size_t i, unsigned char lo = 0x80, unsigned char hi = 0xBF) {
            return i < n && p[i] >= lo && p[i] <= hi;
        };
        if (c < 0x80) return 1;
        if (c >= 0xC2 && c <= 0xDF) return cont(1) ? 2 : 0;
        if (c == 0xE0) return cont(1, 0xA0) && cont(2) ? 3 : 0;
        if ((c >= 0xE1 && c <= 0xEC) || c == 0xEE || c == 0xEF) return cont(1) && cont(2) ? 3 : 0;
        if (c == 0xED) return cont(1, 0x80, 0x9F) && cont(2) ? 3 : 0;
        if (c == 0xF0) return cont(1, 0x90) && cont(2) && cont(3) ? 4 : 0;
        if (c >= 0xF1 && c <= 0xF3) return cont(1) && cont(2) && cont(3) ? 4 : 0;
        if (c == 0xF4) return cont(1, 0x80, 0x8F) && cont(2) && cont(3) ? 4 : 0;
        return 0;   // 80-C1 (a stray continuation / overlong lead) and F5-FF are never legal
    }

    // The game's 8-bit text -> UTF-8 through the ANSI codepage. Never fails: if Windows cannot convert
    // the run, each byte becomes U+FFFD. The run holds only bytes >= 0x80, so the result can never carry
    // a quote, a backslash or a control character that would still need escaping.
    std::string AnsiToUtf8(const char* s, std::size_t n)
    {
        const int len = static_cast<int>(n);
        const int wn  = ::MultiByteToWideChar(CP_ACP, 0, s, len, nullptr, 0);
        if (wn > 0) {
            std::wstring w(static_cast<std::size_t>(wn), L'\0');
            ::MultiByteToWideChar(CP_ACP, 0, s, len, w.data(), wn);
            const int un = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), wn, nullptr, 0, nullptr, nullptr);
            if (un > 0) {
                std::string u(static_cast<std::size_t>(un), '\0');
                ::WideCharToMultiByte(CP_UTF8, 0, w.data(), wn, u.data(), un, nullptr, nullptr);
                return u;
            }
        }
        std::string out;
        for (std::size_t i = 0; i < n; ++i) out += "\xEF\xBF\xBD";
        return out;
    }

    std::atomic<bool> g_convertLogged{ false };   // say it once per session: the VR test greps for it

    std::string JsonEscape(const std::string& s)
    {
        std::string out;
        out.reserve(s.size() + 8);
        const auto*       p         = reinterpret_cast<const unsigned char*>(s.data());
        const std::size_t n         = s.size();
        bool              converted = false;
        for (std::size_t i = 0; i < n;) {
            const unsigned char c = p[i];
            if (c < 0x80) {
                switch (c) {
                case '"':  out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                        out += buf;
                    } else {
                        out += static_cast<char>(c);
                    }
                }
                ++i;
                continue;
            }
            if (const std::size_t len = Utf8SeqLen(p + i, n - i)) {   // already UTF-8: keep it as is
                out.append(s, i, len);
                i += len;
                continue;
            }
            std::size_t j = i;                                        // the game's own 8-bit text
            while (j < n && p[j] >= 0x80 && !Utf8SeqLen(p + j, n - j)) ++j;
            out += AnsiToUtf8(s.data() + i, j - i);
            converted = true;
            i         = j;
        }
        if (converted && !g_convertLogged.exchange(true, std::memory_order_relaxed)) {
            logger::info("[PROMPT-STATE] a name was not UTF-8 (the game's 8-bit text) - converted for "
                         "SkyrimNet: '{}'. Before 1.1.9 this made SkyrimNet reject the whole file.", out);
        }
        return out;
    }

    std::uint64_t UuidOf(std::uint32_t fid)   // caller holds g_mtx
    {
        auto it = g_uuid.find(fid);
        if (it != g_uuid.end() && it->second != 0) return it->second;
        const std::uint64_t u = PublicFormIDToUUID ? PublicFormIDToUUID(fid) : 0;
        g_uuid[fid] = u;
        return u;
    }

    void Field(std::ostringstream& js, const char* key, const std::string& v)
    {
        js << ",\"" << key << "\":\"" << JsonEscape(v) << "\"";
    }

    // Builds the whole file, writes it to a temp file and swaps it in, so SkyrimNet's read_json can
    // never parse a half-written file. Writes only when the text changed.
    // ★ build 1.2.7: `gen` = the load-boundary generation the text was composed in. A pass that was still composing
    // when Reset ran publishes nothing (checked under g_mtx, the lock Reset bumps it under), and the temp file has
    // one writer at a time - a pass on a VR worker thread and Reset on the main thread can no longer interleave.
    void Publish(const std::string& text, const char* why, int npcs, std::uint32_t gen)
    {
        std::scoped_lock fl(g_fileMtx);
        {
            std::lock_guard lk(g_mtx);
            if (gen != g_gen.load()) return;
            if (text == g_lastText) return;
            g_lastText = text;
        }
        ++g_pfWrites;
        std::error_code ec;
        std::filesystem::create_directories(kDir, ec);
        {
            std::ofstream f(kTmp, std::ios::binary | std::ios::trunc);
            if (!f) {
                logger::warn("[PROMPT-STATE] cannot open {} for writing ({}) - state NOT published", kTmp.string(), why);
                return;
            }
            f.write(text.data(), static_cast<std::streamsize>(text.size()));
        }
        if (!::MoveFileExW(kTmp.wstring().c_str(), kFile.wstring().c_str(),
                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const auto err = ::GetLastError();
            std::ofstream f(kFile, std::ios::binary | std::ios::trunc);
            if (!f) {
                logger::warn("[PROMPT-STATE] swap failed (err {}) and direct write failed ({})", err, why);
                return;
            }
            f.write(text.data(), static_cast<std::streamsize>(text.size()));
            logger::warn("[PROMPT-STATE] swap failed (err {}) - wrote directly instead ({})", err, why);
        }
        logger::info("[PROMPT-STATE] {} -> {} npc(s), {} bytes", why, npcs, text.size());
    }

    // ═══════════════════════════════════════════════════════════════════════════
    // ★★ build 1.2.7 (2026-10-29) - THE CHANGE-DRIVEN REFRESH (see PromptState.h for the why).
    // ═══════════════════════════════════════════════════════════════════════════
    using Clock = std::chrono::steady_clock;

    // ── the marks: any thread. A LEAF lock - held for an insert or a swap, never across a call into anything. ──
    std::mutex                        g_markMtx;
    std::unordered_set<std::uint32_t> g_marked;
    bool                              g_allMarked = true;    // the first pass rebuilds everyone it can
    std::string                       g_markWhy   = "load";  // the latest reason - the publish line's "why"
    // ★ build 1.2.9d THE SELF-CHECK SETTLE (the user's 11-01 15:29 ddabf: ONE "STALE" at 15:29:13.472 inside Devious Devices' own
    // equip churn - her worn_visible flipped +56 / -56 / +56 / -56 / +56 between 12.420 and 13.693, each flip with its event: a
    // transient, not a missed trigger). The time of her last equip / unequip / clothing / pull / re-assert / re-equip mark, under
    // g_markMtx; a "check" rebuild that differs within kSettleS of it logs "check - settling after an equip", never STALE.
    std::unordered_map<std::uint32_t, std::chrono::steady_clock::time_point> g_lastEquip;
    constexpr double kSettleS = 2.0;

    // ── the cache: touched ONLY inside RunBatch. SKSE never runs two of its tasks at once (one drain, one lock). ──
    struct Cached {
        bool          present = false;   // PromptEntry had something to publish (the player: a visible device)
        bool          loaded  = false;   // her 3D was loaded at the last pass - false = rebuild the moment she loads
        std::uint32_t signals = 0;       // WornDevices::PromptSignals when she was composed
        float         dueDay  = std::numeric_limits<float>::infinity();
        double        dueReal = std::numeric_limits<double>::infinity();
        WornDevices::PromptFields f;     // what she was composed with (the player: name + wornVisible only)
        std::string   body;              // her entry after "formId" (the player: the whole "player" block)
    };
    // why: "new" (no entry yet) / "event" (marked) / "loaded" (came into the loaded area) / "due" (her clock) /
    // "signal" (dead, vibrating, renamed) / "check" (the selfcheck switch - nothing said she changed)
    struct Job { std::uint32_t fid; const char* why; };

    std::unordered_map<std::uint32_t, Cached> g_cache;
    std::deque<Job>                           g_queue;
    std::vector<std::uint32_t>                g_order;          // the file's NPC order (PromptActors, the player out)
    bool                                      g_inPass      = false;
    bool                                      g_changed     = true;   // the file's text may have moved this pass
    bool                                      g_uuidPending = false;  // an entry still has uuid 0 - retry every pass
    std::uint32_t                             g_passGen     = 0;
    std::string                               g_passWhy     = "load";
    std::unordered_set<std::uint32_t>         g_uuidWarned;

    // ── the runner: the ONE thread that queues our batches ──
    std::mutex              g_runMtx;
    std::condition_variable g_runCv;
    bool                    g_runWanted = false;   // under g_runMtx
    bool                    g_batchRan  = false;   // under g_runMtx
    std::once_flag          g_runStarted;

    // ── [PERF], once a minute. The pass counters are RunBatch's own; the tick counters arrive from another task. ──
    std::uint64_t              g_pfPasses = 0, g_pfBatches = 0, g_pfBuilt = 0, g_pfChecked = 0, g_pfUs = 0, g_pfWorstUs = 0;
    std::atomic<std::uint64_t> g_tkRuns{ 0 }, g_tkActors{ 0 }, g_tkUs{ 0 }, g_tkWorstUs{ 0 };
    Clock::time_point          g_pfSince = Clock::now();

    using PF = WornDevices::PromptFields;
    struct FieldDef { const char* key; std::string PF::*member; };
    // ⚠ THE FILE'S KEY ORDER - byte-identical to the 1.3.0 writer: name first, then exactly these.
    constexpr FieldDef kFields[] = {
        { "name", &PF::name },           { "worn", &PF::worn },           { "worn_visible", &PF::wornVisible },
        { "gag", &PF::gag },             { "blind", &PF::blind },         { "arms", &PF::arms },
        { "legs", &PF::legs },           { "all", &PF::all },             { "deaf", &PF::deaf },
        { "after", &PF::after },         { "after_visible", &PF::afterVisible },
        { "ungag", &PF::ungag },         { "unblind", &PF::unblind },     { "undeaf", &PF::undeaf },
        { "unbound_arms", &PF::unboundArms }, { "unbound_legs", &PF::unboundLegs }, { "unbound_all", &PF::unboundAll },
    };

    std::string NameOf(RE::Actor* a)
    {
        const char* dn = a ? a->GetDisplayFullName() : nullptr;   // TESObjectREFR - the name a template sees
        return dn ? dn : "";
    }

    std::string BodyOf(const PF& e)
    {
        std::ostringstream js;
        for (const auto& fd : kFields) Field(js, fd.key, e.*fd.member);
        return js.str();
    }

    // Which fields moved, for the log - so the next user report names the NPC and the field that changed (the 10-26
    // reporter's file flipped 10151 <-> 10207 bytes every ~30 s and nothing in the log said whose entry it was).
    std::string DiffOf(const Cached& o, const Cached& n)
    {
        if (o.present != n.present) return n.present ? "back in the file" : "dropped from the file";
        if (!n.present) return {};
        std::string d;
        for (const auto& fd : kFields) {
            const std::string& x = o.f.*fd.member;
            const std::string& y = n.f.*fd.member;
            if (x == y) continue;
            if (!d.empty()) d += ", ";
            d += std::format("{} ({:+d} bytes)", fd.key,
                             static_cast<long long>(y.size()) - static_cast<long long>(x.size()));
        }
        return d;
    }

    void Wake();

    // Who this pass rebuilds. Takes the marks, drops entries whose NPC left the tracked set, then queues every LOADED
    // NPC that is new, marked, just loaded, due or signalled (and, under selfcheck, every other loaded one too).
    void Plan()
    {
        std::unordered_set<std::uint32_t> marked;
        bool all = false;
        {
            std::scoped_lock lk(g_markMtx);
            marked.swap(g_marked);
            all         = g_allMarked;
            g_allMarked = false;
            g_passWhy   = g_markWhy;
            g_markWhy   = "poll";
        }
        const bool check = WornDevices::PromptSelfCheck();
        float  day  = 0.0f;
        double real = 0.0;
        WornDevices::PromptClock(day, real);

        std::vector<std::uint32_t> order = WornDevices::PromptActors();
        order.erase(std::remove(order.begin(), order.end(), 0x14u), order.end());   // the player has her own block
        for (auto it = g_cache.begin(); it != g_cache.end();) {
            if (it->first != 0x14 && std::find(order.begin(), order.end(), it->first) == order.end()) {
                if (it->second.present) g_changed = true;          // she drops out of the file
                it = g_cache.erase(it);
            } else {
                ++it;
            }
        }
        if (order != g_order) g_changed = true;                     // the order is part of the text
        g_order = std::move(order);

        auto consider = [&](std::uint32_t fid, RE::Actor* a, bool loaded) {
            auto c = g_cache.find(fid);
            if (!loaded) {
                // ★ LOADED ONLY (the user, 2026-10-29: "Yes, only close one"). Her last entry - and her factions - stay
                // as they were; she is rebuilt the moment she loads, whatever happened meanwhile.
                if (c != g_cache.end()) c->second.loaded = false;
                return;
            }
            const char* why = nullptr;
            if (c == g_cache.end())                                       why = "new";
            else if (all || marked.count(fid))                            why = "event";
            else if (!c->second.loaded)                                   why = "loaded";
            else if (day >= c->second.dueDay || real >= c->second.dueReal) why = "due";
            else if (WornDevices::PromptSignals(a) != c->second.signals)  why = "signal";
            else if (NameOf(a) != c->second.f.name)                       why = "signal";
            else if (check)                                               why = "check";
            if (why) g_queue.push_back({ fid, why });
        };
        for (const std::uint32_t fid : g_order) {
            auto* f = RE::TESForm::LookupByID(fid);
            auto* a = f ? f->As<RE::Actor>() : nullptr;
            if (!a) {                                                    // the form is gone: so is her entry
                if (auto c = g_cache.find(fid); c != g_cache.end()) {
                    if (c->second.present) g_changed = true;
                    g_cache.erase(c);
                }
                continue;
            }
            consider(fid, a, a->Is3DLoaded());
        }
        if (auto* pc = RE::PlayerCharacter::GetSingleton()) consider(0x14, pc, true);
    }

    // Rebuild one entry - the same calls the 1.3.0 Refresh made for her, now for her alone.
    void Compose(const Job& j)
    {
        auto* f = RE::TESForm::LookupByID(j.fid);
        auto* a = f ? f->As<RE::Actor>() : nullptr;
        if (!a) {
            if (auto c = g_cache.find(j.fid); c != g_cache.end()) {
                if (c->second.present) g_changed = true;
                g_cache.erase(c);
            }
            return;
        }
        Cached next;
        next.loaded = true;
        float  day  = 0.0f;
        double real = 0.0;
        WornDevices::PromptClock(day, real);   // BEFORE composing - see PromptDue
        if (j.fid == 0x14) {
            // ★ 2026-09-19 - THE PLAYER, outside "npcs" (the reasons are in the 1.3.0 comment kept below Reset): the
            // VISIBLE report only, written only when something on her can be seen.
            next.f.name        = NameOf(a);
            next.f.wornVisible = WornDevices::Report(a, true);
            next.present       = !next.f.wornVisible.empty();
            if (next.present) {
                std::ostringstream js;
                js << ",\"player\":{\"name\":\"" << JsonEscape(next.f.name) << "\"";
                Field(js, "worn_visible", next.f.wornVisible);
                js << "}";
                next.body = js.str();
            }
        } else {
            next.present = WornDevices::PromptEntry(a, next.f);
            // ⚠ (the review) PromptEntry's dead / disabled return leaves the name empty, and Plan compares names - every
            // loaded corpse in devices was rebuilt on every pass. The same name PromptEntry sets when it gets that far.
            if (next.f.name.empty()) next.f.name = NameOf(a);
            if (next.present) next.body = BodyOf(next.f);
        }
        next.signals = WornDevices::PromptSignals(a);
        WornDevices::PromptDue(j.fid, day, real, next.dueDay, next.dueReal);
        const bool isCheck = std::strcmp(j.why, "check") == 0;
        ++(isCheck ? g_pfChecked : g_pfBuilt);

        auto c = g_cache.find(j.fid);
        if (c == g_cache.end()) {
            if (next.present) g_changed = true;
            g_cache.emplace(j.fid, std::move(next));
            return;
        }
        if (const std::string d = DiffOf(c->second, next); !d.empty()) {
            // ⚠ build 1.2.7b: a "check" job is composed a few ms (a batch or two) AFTER Plan judged her unchanged. Her clock
            // edge may have fallen, a signal moved or an event marked her in between - then the normal path would have
            // rebuilt her on the next pass anyway, and calling it STALE would be a false alarm in the ddabf verdict.
            bool caught = false;
            bool settling = false;                                   // 1.2.9d: inside an equip's settle window
            if (isCheck) {
                bool markedSince = false;
                {
                    std::scoped_lock lk(g_markMtx);
                    markedSince = g_marked.count(j.fid) != 0;
                    if (auto le = g_lastEquip.find(j.fid); le != g_lastEquip.end())
                        settling = std::chrono::duration<double>(std::chrono::steady_clock::now() - le->second).count() <= kSettleS;
                }
                caught = markedSince || day >= c->second.dueDay || real >= c->second.dueReal ||
                         next.signals != c->second.signals || next.f.name != c->second.f.name;
            }
            if (isCheck && !caught && !settling)
                logger::warn("[PROMPT-STATE] SELFCHECK 0x{:08X} '{}': {} - STALE, nothing marked her and nothing was due. "
                             "Please send this log.", j.fid, next.f.name, d);
            else
                logger::info("[PROMPT-STATE] 0x{:08X} '{}' rebuilt ({}): {}", j.fid, next.f.name,
                             !isCheck ? j.why : caught ? "check - came due meanwhile" : "check - settling after an equip", d);
        }
        if (c->second.present != next.present || c->second.body != next.body) g_changed = true;
        c->second = std::move(next);
    }

    // The file, from the cache, in PromptActors' order - the same text the 1.3.0 writer produced.
    void Assemble()
    {
        std::ostringstream js;
        js << "{\"version\":1,\"npcs\":[";
        int  n       = 0;
        bool first   = true;
        bool pending = false;
        for (const std::uint32_t fid : g_order) {
            auto c = g_cache.find(fid);
            if (c == g_cache.end() || !c->second.present) continue;
            std::uint64_t uuid = 0;
            {
                std::lock_guard lk(g_mtx);
                uuid = UuidOf(fid);
            }
            if (!first) js << ",";
            first = false;
            ++n;
            js << "{\"uuid\":" << uuid << ",\"formId\":" << fid << c->second.body << "}";
            if (uuid == 0) {
                pending = true;
                // build 1.2.7: said ONCE per NPC (it was said on every 3 s rebuild); still re-resolved on every pass.
                if (g_uuidWarned.insert(fid).second)
                    logger::warn("[PROMPT-STATE] 0x{:08X} '{}' has no SkyrimNet UUID yet - re-resolved on every pass until it has",
                                 fid, c->second.f.name);
            }
        }
        js << "]";
        if (auto c = g_cache.find(0x14); c != g_cache.end() && c->second.present) js << c->second.body;
        js << "}";
        g_uuidPending = pending;
        Publish(js.str(), g_passWhy.c_str(), n, g_passGen);
    }

    void MaybeLogPerf()
    {
        const auto   now  = Clock::now();
        const double secs = std::chrono::duration<double>(now - g_pfSince).count();
        if (secs < 60.0) return;
        const std::string checked = g_pfChecked ? std::format(" (+{} selfcheck rebuilds)", g_pfChecked) : std::string();
        logger::info("[PERF] last {:.0f} s - prompt state: {} pass(es), {} entry(s) rebuilt{} in {} batch(es) of at most {}, "
                     "{} us in all, worst batch {} us, {} file write(s) | poll ticks: {} run(s), {} NPC-tick(s), {} us in all, "
                     "worst run {} us",
                     secs, g_pfPasses, g_pfBuilt, checked, g_pfBatches, WornDevices::PromptBudget(), g_pfUs, g_pfWorstUs,
                     g_pfWrites.exchange(0), g_tkRuns.exchange(0), g_tkActors.exchange(0), g_tkUs.exchange(0),
                     g_tkWorstUs.exchange(0));
        g_pfPasses = g_pfBatches = g_pfBuilt = g_pfChecked = g_pfUs = g_pfWorstUs = 0;
        g_pfSince = now;
    }

    // ONE batch - an SKSE task. Plans a pass if none is running, rebuilds at most `npcsperframe` entries, and either
    // asks the runner for the next batch (a later drain) or, the queue empty, assembles and publishes the file.
    void RunBatch()
    {
        const auto t0 = Clock::now();
        if (const std::uint32_t gen = g_gen.load(); gen != g_passGen) {
            // A load boundary since the last batch: nothing composed before it survives.
            g_cache.clear();
            g_queue.clear();
            g_order.clear();
            g_uuidWarned.clear();
            g_inPass  = false;
            g_changed = true;
            g_passGen = gen;
        }
        if (!g_inPass) {
            Plan();
            g_inPass = true;
            ++g_pfPasses;
        }
        const int budget = WornDevices::PromptBudget();
        for (int n = 0; n < budget && !g_queue.empty(); ++n) {
            const Job j = g_queue.front();
            g_queue.pop_front();
            Compose(j);
        }
        ++g_pfBatches;
        const bool more = !g_queue.empty();
        if (!more) {
            g_inPass = false;
            if (g_changed || g_uuidPending) Assemble();
            g_changed = false;
        }
        const auto us = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0).count());
        g_pfUs += us;
        g_pfWorstUs = (std::max)(g_pfWorstUs, us);
        MaybeLogPerf();
        if (more) Wake();
    }

    // The runner. Queues ONE batch, waits until that batch has RUN, then gives the drain it ran in time to end, so
    // the next batch lands in a later drain = a later frame.
    // ⛔ NOT an AddTask from inside RunBatch: SKSE's drain loops until its queue is empty, so a task queued from a task
    // runs in the SAME drain (SKSE VR Hooks_Threads.cpp:17-26; KNOWLEDGEBASE "AddTask from inside a task is NOT a
    // one-frame delay"). SKSE VR holds its lock for the whole drain, so our AddTask here waits for the drain to end.
    // ⚠ Upstream SKSE64 (SE / AE - the platform that stutters) pops under the lock and runs each task OUTSIDE it, so a
    // push made while its drain is still running joins that drain: the 10 ms after our batch ran is what keeps the next
    // batch out of it. Only a drain still busy 10 ms after ours (another mod's heavy task the same frame) can take two.
    // ⚠ ONE batch outstanding at a time, always (the review): a batch that has not run yet is waited for, never doubled.
    void RunnerLoop()
    {
        for (;;) {
            {
                std::unique_lock lk(g_runMtx);
                g_runCv.wait(lk, [] { return g_runWanted; });
                g_runWanted = false;
                g_batchRan  = false;
            }
            auto* tasks = SKSE::GetTaskInterface();
            if (!tasks) continue;
            // ⚠ No lock of ours is held across AddTask - it may block on SKSE's task lock (TaskRelay.h, 1.3.6).
            tasks->AddTask([]() {
                try {
                    RunBatch();
                } catch (const std::exception& ex) {
                    logger::error("[PROMPT-STATE] a rebuild batch threw: {}", ex.what());
                } catch (...) {
                    logger::error("[PROMPT-STATE] a rebuild batch threw");
                }
                {
                    std::scoped_lock lk(g_runMtx);
                    g_batchRan = true;
                }
                g_runCv.notify_all();
            });
            {
                std::unique_lock lk(g_runMtx);
                // A batch that has not run is waited for - however long a load screen takes. Said once, so a silent
                // "the file stopped updating" can be read from the log if SKSE ever stopped running tasks.
                bool warned = false;
                while (!g_runCv.wait_for(lk, std::chrono::seconds(30), [] { return g_batchRan; })) {
                    if (!warned) {
                        logger::warn("[PROMPT-STATE] a rebuild batch was queued 30 s ago and has not run yet - still waiting for it");
                        warned = true;
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    void Wake()
    {
        std::call_once(g_runStarted, [] { std::thread(RunnerLoop).detach(); });
        {
            std::scoped_lock lk(g_runMtx);
            g_runWanted = true;
        }
        g_runCv.notify_all();
    }
}

namespace PromptState
{
    void Install()
    {
        HMODULE h = ::LoadLibraryA("SkyrimNet");
        if (h) {
            auto* getVersion = reinterpret_cast<int (*)()>(::GetProcAddress(h, "PublicGetVersion"));
            const int version = getVersion ? getVersion() : 0;
            if (version >= 3) {
                PublicFormIDToUUID = reinterpret_cast<std::uint64_t (*)(std::uint32_t)>(
                    ::GetProcAddress(h, "PublicFormIDToUUID"));
            }
            logger::info("[PROMPT-STATE] SkyrimNet API v{} - FormIDToUUID {}", version,
                         PublicFormIDToUUID ? "resolved" : "MISSING (entries will carry uuid 0 and never match)");
        } else {
            logger::warn("[PROMPT-STATE] SkyrimNet.dll not loaded - prompt state is written but nothing reads it");
        }
        Reset();
    }

    void Reset()
    {
        std::uint32_t gen = 0;
        {
            std::lock_guard lk(g_mtx);
            g_uuid.clear();
            g_lastText.clear();   // force the write even if the file already reads empty
            gen = g_gen.fetch_add(1) + 1;   // build 1.2.7: a pass still composing for the old save publishes nothing
        }
        {
            std::scoped_lock lk(g_markMtx);   // the cache itself is dropped by the next batch (it sees the new gen)
            g_marked.clear();
            g_lastEquip.clear();              // 1.2.9d: the settle windows belong to the timeline that saw them
            g_allMarked = true;
            g_markWhy   = "load";
        }
        Publish("{\"version\":1,\"npcs\":[]}", "empty (load boundary)", 0, gen);
    }

    void RequestRefresh(const char* why, std::uint32_t fid)
    {
        {
            std::scoped_lock lk(g_markMtx);
            if (fid) g_marked.insert(fid);
            g_markWhy = why ? why : "?";
            // 1.2.9d: an equip-family mark starts her settle window (the self-check's)
            if (fid && why) {
                for (const char* w : { "equip", "clothing", "pull", "re-assert", "re-equip", "unequip" })
                    if (std::strcmp(why, w) == 0) { g_lastEquip[fid] = std::chrono::steady_clock::now(); break; }
            }
        }
        Wake();   // the runner thread queues the task - safe from inside any sink (TaskRelay.h's rule)
    }

    void RequestRefreshAll(const char* why)
    {
        {
            std::scoped_lock lk(g_markMtx);
            g_allMarked = true;
            g_markWhy   = why ? why : "?";
        }
        Wake();
    }

    void MarkDirty(std::uint32_t fid)
    {
        if (!fid) return;
        std::scoped_lock lk(g_markMtx);
        g_marked.insert(fid);
    }

    void Poll()
    {
        Wake();
    }

    void NoteTicks(std::uint64_t micros, std::size_t actors)
    {
        ++g_tkRuns;
        g_tkActors += actors;
        g_tkUs += micros;
        auto w = g_tkWorstUs.load();
        while (micros > w && !g_tkWorstUs.compare_exchange_weak(w, micros)) {}
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Kept from the 1.3.0 writer for its reasoning - the player's block is now built in Compose (above), same text.
//
        // ★★ 2026-09-19 - THE PLAYER, and why this sits OUTSIDE "npcs".
        //
        // Until today nothing ever told an NPC what the PLAYER was wearing: PromptEntry returns
        // false on 0x14 by construction, so no prompt could describe it. Measured cost, 20:22 on
        // 2026-09-19: Carmella locked cuffs onto the player through our own action, the player
        // asked three times to have them off, and she answered that they were already off - her
        // action menu listed them, but nothing in her CONTEXT said the player wore anything, so
        // the model was being consistent with what it had been told.
        //
        // ⛔ NOT an entry in "npcs": that array is walked by uuid and the state factions are
        // written from PromptEntry, so a player row there would put the player in DDSN_Wearing and
        // friends and make the player eligible for device ACTIONS. Top-level "player" is read by
        // exactly one prompt and by nothing else.
        //
        // ⚠ The VISIBLE report only (observerView = true) - the same observer rule as 0950: an NPC
        // learns what could be SEEN on the player, never a plug under their clothes.
        // ⚠ Report() walks worn armour, so this costs one pass per refresh and only when the
        // player has something on; an empty report writes no key at all and the prompt renders
        // nothing (the `{}` return-shape rule lives on the template side).
// ─────────────────────────────────────────────────────────────────────────────
