#pragma once
// MW2_DVAR_LOG=<name>,<name>,...: the named dvars' values in the log.
//
// Advanced Warfare's executables have no Com_Printf (docs/switches.md), so a
// dvar's name typed at the console answers nothing and there is no line to
// hook. The answer is read here instead, out of the dvar itself: the pointer a
// registration returns (graphics_preset.cpp hooks the one routine every
// registration goes through, in all three executables), whose layout is name
// +0, flags +4, type +8, the current value +12 and the default +44.
//
// Each named dvar is one line, `dvar: <name> = <value> (default <default>)`,
// or `dvar: <name> not found` for a name no registration has had:
//  * once a level runs: 15 s after `sv_running` reads 1, each time it goes
//    from 0 to 1 (the settle the graphics levels' turn waits). The title sets
//    `sv_running` when a level's load begins (a Windows run: in the present
//    after `devmap`), so where a load takes longer than that this line comes
//    before the level is in play;
//  * after a console line: 30 presents after the pump queued one (MW2_CONSOLE,
//    a key, the graphics levels' own asks), by when the title has carried it
//    out; lines queued within those presents share the one answer;
//  * and, for that reason, a dvar alone whenever its value is not the one its
//    last line said (a level's script set it, a load ended): looked at every
//    30 presents, once the dvar has had a line, and not while a console line
//    waits for its answer. So the last line of a dvar is its value.
// Unset, there is no object and nothing is read or said.
//
// The class is here so that a test drives it with a guest of its own.
#include "guest.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>

namespace dvar_log
{
    constexpr uint32_t kTypeAt = 8, kValueAt = 12, kDefaultAt = 44;
    constexpr uint8_t kTypeBool = 0, kTypeFloat = 1, kTypeInt = 5;
    constexpr const char* kRunning = "sv_running";
    constexpr uint64_t kSettleMs = 15000;
    constexpr uint64_t kConsoleFrames = 30, kLookFrames = 30;

    // ---- the runtime's side (dvar_log.cpp) -----------------------------------
    // The title registered a dvar: the routine's name argument and the dvar it
    // returned. Any thread.
    void Registered(uint32_t name, uint32_t dvar);
    // The console's pump queued a line for the title. Any thread.
    void ConsoleRan();
    // The title presented a frame. The presenting thread.
    void Present();

    // A dvar's names are found whatever their case, as the title finds them.
    inline bool SameName(const char* a, const char* b)
    {
        for (;; a++, b++)
        {
            const char x = *a >= 'A' && *a <= 'Z' ? char(*a + 32) : *a;
            const char y = *b >= 'A' && *b <= 'Z' ? char(*b + 32) : *b;
            if (x != y) return false;
            if (!x) return true;
        }
    }

    // The value at `at` of a dvar of that type, as it is typed at the console.
    // A type that is not one number (a vector, a string, a colour) is said as
    // its type and its first word.
    inline std::string Text(uint8_t type, uint32_t at)
    {
        char text[40];
        const uint32_t word = *GuestPtr<be32>(at);
        if (type == kTypeBool) std::snprintf(text, sizeof text, "%d", *GuestPtr<uint8_t>(at) != 0 ? 1 : 0);
        else if (type == kTypeInt) std::snprintf(text, sizeof text, "%d", int32_t(word));
        else if (type == kTypeFloat)
        {
            float real;
            std::memcpy(&real, &word, sizeof real);
            std::snprintf(text, sizeof text, "%g", double(real));
        }
        else std::snprintf(text, sizeof text, "type %u, 0x%08X", unsigned(type), word);
        return text;
    }

    class Log
    {
    public:
        // `names`: MW2_DVAR_LOG's text, names separated by commas; spaces
        // around a name, empty names and a name given twice are dropped.
        explicit Log(const char* names)
        {
            std::string name;
            const auto add = [&] {
                const size_t from = name.find_first_not_of(" \t"), to = name.find_last_not_of(" \t");
                if (from != std::string::npos)
                {
                    const std::string trimmed = name.substr(from, to - from + 1);
                    bool known = false;
                    for (const Slot& slot : m_slots) known = known || SameName(slot.name.c_str(), trimmed.c_str());
                    if (!known) m_slots.emplace_back().name = trimmed;
                }
                name.clear();
            };
            for (const char* at = names ? names : ""; *at; at++)
            {
                if (*at == ',') add();
                else name += *at;
            }
            add();
        }

        size_t Names() const { return m_slots.size(); }

        void Note(const char* name, uint32_t dvar)
        {
            if (!name || !dvar) return;
            for (Slot& slot : m_slots)
                if (SameName(slot.name.c_str(), name)) slot.dvar.store(dvar, std::memory_order_release);
            if (SameName(kRunning, name)) m_running.store(dvar, std::memory_order_release);
        }

        void ConsoleRan() { m_console.store(true, std::memory_order_release); }

        // One present of the title, at `milliseconds` on a clock of the
        // caller's; `say` is given each line.
        template<class Say> void Present(uint64_t milliseconds, Say&& say)
        {
            m_frame++;
            const uint32_t flag = m_running.load(std::memory_order_acquire);
            const bool running = flag && *GuestPtr<uint8_t>(flag + kValueAt) != 0;
            if (running && !m_wasRunning) { m_settling = true; m_playDue = milliseconds + kSettleMs; }
            if (!running) m_settling = false;
            m_wasRunning = running;

            bool due = false;
            if (m_settling && milliseconds >= m_playDue) { m_settling = false; due = true; }
            if (m_console.exchange(false, std::memory_order_acq_rel) && !m_answering)
            {
                m_answering = true;
                m_consoleDue = m_frame + kConsoleFrames - 1;   // this present is the first of the 30
            }
            if (m_answering && m_frame >= m_consoleDue) { m_answering = false; due = true; }
            if (due)
            {
                for (Slot& slot : m_slots) Line(slot, say);
                return;
            }
            if (m_answering || m_frame % kLookFrames != 0) return;
            for (Slot& slot : m_slots)
            {
                if (!slot.said) continue;
                const uint32_t dvar = slot.dvar.load(std::memory_order_acquire);
                if (dvar != slot.saidDvar || (dvar && Raw(dvar) != slot.saidRaw)) Line(slot, say);
            }
        }

    private:
        struct Slot
        {
            std::string name;
            std::atomic<uint32_t> dvar{ 0 };
            // What the slot's last line was of (the presenting thread's).
            bool said = false;
            uint32_t saidDvar = 0, saidRaw = 0;
        };

        // What a change of the value changes: a bool's byte, the first word
        // of anything else.
        static uint32_t Raw(uint32_t dvar)
        {
            if (*GuestPtr<uint8_t>(dvar + kTypeAt) == kTypeBool) return *GuestPtr<uint8_t>(dvar + kValueAt);
            return *GuestPtr<be32>(dvar + kValueAt);
        }

        template<class Say> static void Line(Slot& slot, Say&& say)
        {
            char line[192];
            const uint32_t dvar = slot.dvar.load(std::memory_order_acquire);
            slot.said = true;
            slot.saidDvar = dvar;
            slot.saidRaw = dvar ? Raw(dvar) : 0;
            if (!dvar) std::snprintf(line, sizeof line, "dvar: %s not found", slot.name.c_str());
            else
            {
                const uint8_t type = *GuestPtr<uint8_t>(dvar + kTypeAt);
                std::snprintf(line, sizeof line, "dvar: %s = %s (default %s)", slot.name.c_str(),
                              Text(type, dvar + kValueAt).c_str(), Text(type, dvar + kDefaultAt).c_str());
            }
            say(static_cast<const char*>(line));
        }

        std::deque<Slot> m_slots;           // a deque: the slots are never moved
        std::atomic<uint32_t> m_running{ 0 };
        std::atomic<bool> m_console{ false };
        uint64_t m_frame = 0, m_consoleDue = 0, m_playDue = 0;
        bool m_wasRunning = false, m_settling = false, m_answering = false;
    };
}
