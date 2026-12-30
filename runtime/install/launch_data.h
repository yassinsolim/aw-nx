#pragma once
// What the title leaves in its launch data, and what the Switch tells the
// player when it asks to be started again (system_switch.cpp's HandOver, the
// launcher's carrying-on screen). No guest memory, no console: the text can
// be checked on any machine.
//
// Advanced Warfare asks the loader for default.xex with 1016 bytes of launch
// data in more than one place:
//   * Sys_Error (sub_824DEFB8, about ninety callers): snprintf(buffer + 4,
//     900, "e%s", message), XamLoaderSetLaunchData(buffer, 1016), then
//     XLaunchNewImage("default.xex", 0x10000). The title is started again to
//     show the message at its menu. Modern Warfare 3's fatal-error path
//     (sub_8232E638) does the same.
//   * the language change (SetLanguage, sub_821B8FA0 through sub_82242D60):
//     mode 0 at +984, nothing at +4.
// Nothing tells the two apart but byte 4, so the player was told "the game has
// to start again" for an error the title was reporting.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace launch_data
{
    // Sys_Error's snprintf: where the message goes, and the size it is given.
    inline constexpr size_t kMessageAt = 4;
    inline constexpr size_t kMessageMax = 900;
    // A message shown in a dialog or a log line is cut here.
    inline constexpr size_t kShown = 240;

    inline bool Printable(uint8_t c) { return c >= 32 && c < 127; }

    // The printable head of the block, whatever it is: from the first printable
    // byte within its first sixteen (the header's bytes are not text), to the
    // first zero, at most kShown characters, anything else a '?'.
    inline std::string PrintableHead(const uint8_t* data, size_t size)
    {
        size_t at = 0;
        while (at < 16 && at < size && !Printable(data[at])) at++;
        std::string text;
        for (size_t i = at; i < size && i < at + kShown && data[i]; i++)
            text += Printable(data[i]) ? char(data[i]) : '?';
        return text;
    }

    // The message of an error the title is reporting to its own next start:
    // "e<message>" at +4, as Sys_Error writes it. Empty for any other launch
    // data -- the mode of a language change, another executable's menu.
    // Line breaks and tabs inside the message are spaces, the rest of what is
    // not printable a '?', and it is cut at kShown characters.
    inline std::string ErrorMessage(const uint8_t* data, size_t size)
    {
        if (!data || size <= kMessageAt + 1 || data[kMessageAt] != 'e') return {};
        std::string text;
        const size_t end = size < kMessageAt + kMessageMax ? size : kMessageAt + kMessageMax;
        for (size_t i = kMessageAt + 1; i < end && data[i]; i++)
        {
            const uint8_t c = data[i];
            if (c == '\n' || c == '\r' || c == '\t') text += ' ';
            else text += Printable(c) ? char(c) : '?';
        }
        while (!text.empty() && text.back() == ' ') text.pop_back();
        size_t first = 0;
        while (first < text.size() && text[first] == ' ') first++;
        text.erase(0, first);
        if (text.size() > kShown) text.resize(kShown);
        return text;
    }

    // The game's own text keys, for the few a player can meet, as a sentence.
    // Empty for a key not listed: it is then shown as it is.
    inline const char* PlainReason(const std::string& key)
    {
        if (key == "MENU_CONTENT_NOT_AVAILABLE")
            return "the game could not find or open a game file it needs";
        return "";
    }

    // What the player reads for a message the title left: a known key as a
    // plain sentence with the key in brackets after it (for support), any other
    // message as it is. No full stop at the end; see Sentence.
    inline std::string Describe(const std::string& error)
    {
        if (const std::string reason = PlainReason(error); !reason.empty())
        {
            std::string text = reason + " (" + error + ")";
            text[0] = char(text[0] - 'a' + 'A');
            return text;
        }
        return "The game said: " + error;
    }

    // The text ended with a full stop, unless it already ends the way a
    // sentence does, so that what follows it on a screen starts a new one.
    inline std::string Sentence(std::string text)
    {
        if (!text.empty() && text.back() != '.' && text.back() != '!' && text.back() != '?') text += '.';
        return text;
    }

    // The launcher's carrying-on screen: which title is next, and why the game
    // stopped when it did, before the countdown.
    inline std::string ContinueText(bool campaign, const std::string& error, int seconds)
    {
        const std::string what = error.empty()
            ? std::string("The game closed to start ") + (campaign ? "the campaign" : "multiplayer") + "."
            : Sentence(Describe(error));
        return what + " It starts in " + std::to_string(seconds) + ".";
    }

    // The words a log line carries when the title stopped: the message and, when
    // the engine had been refused a fastfile, the last one (`lastFile`, which
    // may be empty; `secondsAgo` how long before).
    inline constexpr double kRecentSeconds = 5.0;   // an older miss is not what stopped the title

    inline std::string StoppedLine(const std::string& error, const std::string& lastFile, double secondsAgo)
    {
        std::string line = "the title stopped with an error: " + error;
        if (!lastFile.empty() && secondsAgo <= kRecentSeconds)
        {
            char ago[32];
            std::snprintf(ago, sizeof ago, "%.1f", secondsAgo);
            line += "; last .ff it could not open: " + lastFile + " (" + ago + " s before)";
        }
        return line;
    }

    // A fastfile (zone) open that failed is worth remembering: the name of one.
    inline bool IsFastfile(const std::string& path)
    {
        if (path.size() < 3) return false;
        const char* end = path.c_str() + path.size() - 3;
        return end[0] == '.' && (end[1] | 0x20) == 'f' && (end[2] | 0x20) == 'f';
    }

    // Misses every level load has and the engine does not stop for: the title
    // update's copy is asked before the disc's, and "patch_x.ff" / "eng_patch_x.ff"
    // are optional. They are never blamed.
    inline bool IsExpectedMiss(const std::string& path)
    {
        const size_t slash = path.find_last_of("\\/");
        std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
        for (char& c : name) if (c >= 'A' && c <= 'Z') c = char(c + 32);
        if (name.find("patch_") != std::string::npos) return true;
        return path.size() > 7 && (path[6] == ':') && (path[0] | 0x20) == 'u' && (path[1] | 0x20) == 'p' &&
               (path[2] | 0x20) == 'd' && (path[3] | 0x20) == 'a' && (path[4] | 0x20) == 't' && (path[5] | 0x20) == 'e';
    }

    // What the player is told when the title asked to be started again.
    struct Notice
    {
        std::string dialog;    // the error applet's one line
        std::string details;   // and its text
    };

    // `same`: the title asked for its own executable; `multiplayer`: for the
    // multiplayer's; `error`: the message it left (ErrorMessage), if any.
    inline Notice HandOverNotice(bool same, bool multiplayer, const std::string& error)
    {
        Notice notice;
        if (!error.empty())
            notice.dialog = "Advanced Warfare stopped with an error.";
        else
            notice.dialog = same ? "Advanced Warfare has to start again."
                           : multiplayer ? "Advanced Warfare closes to start its multiplayer."
                                         : "Advanced Warfare closes to start its campaign.";
        notice.details = notice.dialog;
        if (!error.empty())
            notice.details += "\n\n" + Sentence(Describe(error));
        notice.details += "\n\nOpen Advanced Warfare from the Homebrew Menu again (hold R while starting a game) and it "
                          "carries on ";
        notice.details += !error.empty() ? "with that message handed to the game"
                        : same           ? "where it left off"
                        : multiplayer    ? "in multiplayer"
                                         : "in the campaign";
        notice.details += ".";
        return notice;
    }

    // Written to next.txt in an executable's place: nothing is to be started,
    // and the launcher shows the message instead.
    inline constexpr const char* kStayInLauncher = "launcher";

    // What is to follow when `running` asks for `next` and leaves `error`. The
    // multiplayer that stops with an error asks for the campaign in one case:
    // with title update 17, Exo Zombies when a Compatibility Pack cannot be
    // used (sub_82452048; on the console Exo Zombies was started from the
    // campaign's menu, and its error is told there). Here the player came from
    // the launcher or straight from awmp17.nro, and the campaign neither shows
    // the reason well nor is what was asked for. The error is known by who asks
    // for whom, not by its text, which is in the player's language. Sys_Error
    // asks for its own executable and is not this.
    inline std::string Following(const std::string& running, const std::string& next, const std::string& error)
    {
        const bool sentBack = running == "default_mp.xex" && next == "default.xex" && !error.empty();
        return sentBack ? kStayInLauncher : next;
    }

    // The error applet's text for that.
    inline Notice StoppedNotice(const std::string& error)
    {
        Notice notice;
        notice.dialog = "Advanced Warfare stopped with an error.";
        notice.details = notice.dialog + "\n\n" + Sentence(Describe(error)) +
                         "\n\nExo Zombies needs title update 17 and all six Compatibility Packs in the dlc folder. "
                         "Open Advanced Warfare from the Homebrew Menu again (hold R while starting a game): its "
                         "launcher (aw-nx.nro) says what is missing.";
        return notice;
    }

    // The launcher's screen for it: `missing` is what its own look at the dlc
    // folder did not find (content::Found::Missing), empty when all is there.
    inline std::string StoppedText(const std::string& error, const std::string& missing)
    {
        return Sentence(Describe(error)) + " " +
               (missing.empty()
                    ? std::string("Title update 17 and all six Compatibility Packs are in sdmc:/aw-nx/dlc, so one of "
                                  "them may be damaged: copy them again. HELP AND TOOLS, Report a problem has the "
                                  "game's log, which names a file it could not use.")
                    : "Exo Zombies needs title update 17 and all six Compatibility Packs. Missing or incomplete in "
                      "sdmc:/aw-nx/dlc: " + missing + ".");
    }

    // next.txt: the executable's name on a line, the error's message on the
    // next when there is one. The launcher reads the first line as it always
    // did.
    inline std::string NextFileText(const std::string& xex, const std::string& error)
    {
        std::string text = xex + "\n";
        if (!error.empty()) text += error + "\n";
        return text;
    }

    struct Next
    {
        std::string xex;
        std::string error;
    };

    inline Next ParseNextFile(const std::string& text)
    {
        Next next;
        size_t pos = 0;
        for (int line = 0; line < 2 && pos <= text.size(); line++)
        {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos) end = text.size();
            std::string value = text.substr(pos, end - pos);
            while (!value.empty() && value.back() == '\r') value.pop_back();
            (line == 0 ? next.xex : next.error) = value;
            pos = end + 1;
        }
        for (char& c : next.error)   // printed on the launcher's terminal: no escape sequences from a damaged file
            if (!Printable(uint8_t(c))) c = '?';
        if (next.error.size() > kShown) next.error.resize(kShown);
        return next;
    }
}
