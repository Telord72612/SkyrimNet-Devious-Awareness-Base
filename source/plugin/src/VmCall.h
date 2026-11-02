#pragma once
// ★ 1.1.8 (2026-09-20) PRESENCE-PROVEN STATIC CALLS - report 54.
//
// A published Base v1.0.0 user CTD'd 38 s into a save load (crash-2026-09-20-11-11-01, Skyrim SE
// 1.6.1170, not VR). The fault is an ACCESS VIOLATION reading a null vtable pointer INSIDE the
// engine's own BSScript::Internal::VirtualMachine::DispatchStaticCall - not in our code:
//
//     mov rax, [rcx]      rcx = 0x0000000000000000
//     [0] SkyrimSE.exe+1447D3E      (DispatchStaticCall + 0xAE)
//     [1] VRTE_DDZaZ.dll+0027720    (the lambda inside NarrateDeviceChange)
//
// ⛔ THE RULE THIS FILE EXISTS FOR:
//     DispatchStaticCall into a class that is NOT INSTALLED is a null-deref CTD, not a log line.
//
// That is the opposite of the failure we already knew about: calling an EXISTING class with the
// WRONG ARITY logs cleanly and carries on (KNOWLEDGEBASE, 2026-09-14). A MISSING CLASS kills the
// process. The only thing the engine has to resolve is the class/function pair, so an unresolved
// lookup is used without a check.
//
// How it reached a player: the Base narrates through the AddOn's `VRTEDD_Narrate` (the narration
// moved out of the Base on 2026-09-10) and armed that bridge on `LookupModByName("DD SN AddOn.esp")`
// ALONE. An ESP is not proof its scripts are installed - and AddOn package V1.1-beta shipped that
// ESP with only `VRTEDD_Action.pex`, no `VRTEDD_Narrate.pex`. ESP present, script absent, dispatch
// fires, process dies. The user's ruling: "The base is suppose to work without the DD AddOn, so if
// a CTD happen cause it's looking for the AddOn, than it is our CTD."
//
// ⚠ `TypeIsValid` (IVirtualMachine vtable 0x10) asks the linker to LOAD the type, so a script that
// is installed but has never run still answers true. `GetScriptObjectTypeNoLoad*` (0x0B/0x0C) would
// answer false for an installed-but-cold script and silence a working AddOn - do not swap it in.
//
// ⚠ Call this WHERE THE DISPATCH RUNS - inside the TaskRelay task, never inside an event sink.
// That is TaskRelay.h's whole reason for existing (SKSE VR task-queue lock inversion).
// ⚠ `logger` is a per-.cpp alias (`namespace logger = SKSE::log;` declared AFTER the includes
// in each translation unit), so a HEADER cannot use it - spell SKSE::log::info out here.
#include <mutex>
#include <string>
#include <unordered_map>

namespace VmCall
{
    namespace detail
    {
        inline std::mutex                             mtx;
        inline std::unordered_map<std::string, bool>  present;   // class name -> answer
        inline std::unordered_map<std::string, bool>  logged;    // class name -> already said it
    }

    // Forget every cached answer. Called at kNewGame / kPostLoadGame (main.cpp).
    //
    // Why a cached FALSE must not be permanent: the first answer can be taken during the load
    // storm, and a player can install the missing AddOn and load a save without restarting. A
    // cached TRUE would be safe forever (a loaded type does not go away) but is cleared with it -
    // one extra TypeIsValid per class per load is nothing, and one rule is easier to trust than two.
    inline void ClearCache()
    {
        std::scoped_lock lk(detail::mtx);
        detail::present.clear();
        detail::logged.clear();
    }

    // Is `cls` a script the VM can load? Cached per session; the absence is explained ONCE.
    // `what` is the player-facing consequence, e.g. "the device narration line stays OFF".
    inline bool ClassPresent(RE::BSScript::Internal::VirtualMachine* vm, const char* cls, const char* what)
    {
        if (!vm || !cls || !*cls) return false;

        {
            std::scoped_lock lk(detail::mtx);
            const auto it = detail::present.find(cls);
            if (it != detail::present.end()) return it->second;
        }

        const bool ok = vm->TypeIsValid(RE::BSFixedString(cls));

        bool sayIt = false;
        {
            std::scoped_lock lk(detail::mtx);
            detail::present[cls] = ok;
            if (!ok && !detail::logged[cls]) {
                detail::logged[cls] = true;
                sayIt               = true;
            }
        }
        if (sayIt) {
            SKSE::log::info("[DDZaZ] '{}' is not installed - {}. The Base's own device knowledge, "
                         "state, effects and visibility are unaffected. This is normally an "
                         "incomplete or outdated AddOn install: the AddOn's Scripts folder is "
                         "missing that .pex. (Before 2026-09-20 this crashed the game.)",
                         cls, what ? what : "that line stays OFF");
        }
        return ok;
    }

    // The guarded dispatch. Returns false (and says why, once) when the class is absent.
    // `args` is deleted on BOTH paths, exactly as every call site did by hand before.
    inline bool StaticIfPresent(const char* cls, const char* fn,
                                RE::BSScript::IFunctionArguments* args, const char* what)
    {
        auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
        if (!vm) {
            delete args;
            return false;
        }
        if (!ClassPresent(vm, cls, what)) {
            delete args;
            return false;
        }
        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb;
        vm->DispatchStaticCall(cls, fn, args, cb);
        delete args;
        return true;
    }
}
