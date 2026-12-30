// What the title leaves in its launch data when it asks to be started again
// (runtime/install/launch_data.h), the notice the player is shown, next.txt's
// two lines, and the campaign's half of "Unlock everything"
// (runtime/campaign_unlock.h). Synthetic blocks, laid out as the guest's
// Sys_Error (sub_824DEFB8) and its language change (sub_82242D60) lay them.
#include "campaign_unlock.h"
#include "install/launch_data.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <cstdlib>

namespace
{
    void SetEnv(const char* name, const char* value)
    {
#ifdef _WIN32
        _putenv_s(name, value ? value : "");
#else
        if (value) setenv(name, value, 1);
        else unsetenv(name);
#endif
    }
}

namespace
{
    int failures = 0;
    int checks = 0;

    void Check(bool ok, const char* what)
    {
        checks++;
        if (!ok) { std::printf("FAIL: %s\n", what); failures++; }
    }

    // 1016 bytes, word 0 = 11 as the title's startup sets it; Sys_Error's
    // snprintf(buffer + 4, 900, "e%s", message).
    std::vector<uint8_t> SysError(const char* message)
    {
        std::vector<uint8_t> block(1016, 0);
        block[3] = 11;
        std::snprintf(reinterpret_cast<char*>(block.data()) + 4, 900, "e%s", message);
        return block;
    }

    // A language change: mode 0 at +984, nothing at +4.
    std::vector<uint8_t> LanguageChange()
    {
        std::vector<uint8_t> block(1016, 0);
        block[3] = 11;
        block[905] |= 4;
        block[984] = 0;
        return block;
    }

    std::string Message(const std::vector<uint8_t>& block)
    {
        return launch_data::ErrorMessage(block.data(), block.size());
    }
}

int main()
{
    // ---- the message of an error -------------------------------------------
    Check(Message(SysError("Could not find zone 'sp_utopia'")) == "Could not find zone 'sp_utopia'", "Sys_Error message read back");
    Check(Message(SysError("two\nlines\tand tab\n")) == "two lines and tab", "line breaks are spaces, trailing space cut");
    Check(Message(SysError("")).empty(), "'e' alone is no message");
    Check(Message(LanguageChange()).empty(), "a language change has no message");
    Check(Message(std::vector<uint8_t>(1016, 0)).empty(), "zeroed launch data has none");
    Check(Message(std::vector<uint8_t>(4, 'e')).empty(), "a block too short has none");
    {
        std::vector<uint8_t> block = SysError("x");
        block[4] = 'E';
        Check(Message(block).empty(), "only a lower case 'e' marks an error");
    }
    {
        std::vector<uint8_t> block = SysError("a\x01z");
        Check(Message(block) == "a?z", "a control byte is a '?'");
    }
    {
        const std::string long_text(700, 'q');
        Check(Message(SysError(long_text.c_str())).size() == launch_data::kShown, "a long message is cut");
    }
    {
        // snprintf's 900 stops the message even with no zero after it.
        std::vector<uint8_t> block(1016, 'z');
        block[3] = 11;
        block[4] = 'e';
        Check(Message(block).size() == launch_data::kShown, "an unterminated block is read to a bound");
        Check(launch_data::ErrorMessage(nullptr, 0).empty(), "no data, no message");
    }

    // ---- the printable head the log line shows -----------------------------
    {
        const std::vector<uint8_t> block = SysError("hello");
        Check(launch_data::PrintableHead(block.data(), block.size()) == "ehello", "head starts at the first printable byte");
        const std::vector<uint8_t> mode = LanguageChange();
        Check(launch_data::PrintableHead(mode.data(), mode.size()).empty(), "a mode-only block has no head");
    }

    // ---- the notice ---------------------------------------------------------
    {
        const launch_data::Notice plain = launch_data::HandOverNotice(true, false, "");
        Check(plain.dialog == "Advanced Warfare has to start again.", "same title, no error: the old dialog");
        Check(plain.details.find("where it left off") != std::string::npos, "same title, no error: carries on");
        Check(plain.details.find("The game said") == std::string::npos, "no message, no 'said'");

        const launch_data::Notice error = launch_data::HandOverNotice(true, false, "Could not find zone");
        Check(error.dialog == "Advanced Warfare stopped with an error.", "an error is told as one");
        Check(error.details.find("The game said: Could not find zone") != std::string::npos, "the message is in the details");

        Check(launch_data::HandOverNotice(false, true, "").dialog == "Advanced Warfare closes to start its multiplayer.", "to multiplayer");
        Check(launch_data::HandOverNotice(false, false, "").dialog == "Advanced Warfare closes to start its campaign.", "to campaign");
    }

    // ---- Exo Zombies without a Compatibility Pack ------------------------------
    // The launch data awmp17 left on a PC run with pack 6 taken away: the
    // message, byte 904 set, mode 0, and the campaign asked for.
    {
        const std::string mp = "default_mp.xex", sp = "default.xex", stay = launch_data::kStayInLauncher;
        std::vector<uint8_t> block =
            SysError("A downloadable content package was removed or all profiles are signed out.");
        block[904] = 1;
        const std::string removed = Message(block);
        const std::string next = launch_data::Following(mp, sp, removed);
        Check(next != sp, "zombies stopped by a missing pack does not open the campaign");
        const launch_data::Next read = launch_data::ParseNextFile(launch_data::NextFileText(next, removed));
        Check(read.xex == stay && read.error == removed, "the launcher is told to stay, and why");
        Check(launch_data::Following(mp, sp, "Un contenu a ete supprime") == stay, "in any language");

        const std::string dialog = launch_data::StoppedNotice(removed).details;
        Check(dialog.find(removed) != std::string::npos && dialog.find("carries on") == std::string::npos,
              "the dialog gives the message and promises no carrying on");
        Check(launch_data::StoppedText(removed, "Compatibility Pack 6").find("Compatibility Pack 6.") != std::string::npos,
              "the launcher names the missing pack");
        Check(launch_data::StoppedText(removed, "").find("Missing") == std::string::npos,
              "with every pack there, none is called missing");

        Check(launch_data::Following(mp, sp, "") == sp, "leaving multiplayer for the campaign still does");
        Check(launch_data::Following(mp, mp, "Could not find zone") == mp, "the multiplayer's own errors restart it");
        Check(launch_data::Following(sp, sp, "Could not find zone") == sp, "so do the campaign's");
        Check(launch_data::Following(sp, mp, "") == mp, "the campaign still starts multiplayer");
    }

    // ---- the plain sentence for the game's own keys ---------------------------
    {
        const std::string known = "MENU_CONTENT_NOT_AVAILABLE";
        Check(launch_data::Describe(known) ==
                  "The game could not find or open a game file it needs (MENU_CONTENT_NOT_AVAILABLE)",
              "a known key is a sentence with the key in brackets after it");
        Check(launch_data::Describe("Could not find zone") == "The game said: Could not find zone",
              "an unknown message is shown as it is");
        Check(launch_data::Sentence("abc") == "abc." && launch_data::Sentence("abc.") == "abc." &&
                  launch_data::Sentence("abc?") == "abc?" && launch_data::Sentence("").empty(),
              "a full stop is added when there is none");

        // The carrying-on screen: a full stop before "It starts in".
        Check(launch_data::ContinueText(true, known, 3) ==
                  "The game could not find or open a game file it needs (MENU_CONTENT_NOT_AVAILABLE). It starts in 3.",
              "carrying-on screen, known key: plain text, key in brackets, full stop, countdown");
        Check(launch_data::ContinueText(true, known, 3).find("stopped with this message") == std::string::npos,
              "the raw-key wording is gone");
        Check(launch_data::ContinueText(false, "Disc read error", 2) == "The game said: Disc read error. It starts in 2.",
              "carrying-on screen, unknown message: as it is, with a full stop");
        Check(launch_data::ContinueText(false, "Disc read error.", 2) == "The game said: Disc read error. It starts in 2.",
              "a message with its own full stop gets no second one");
        Check(launch_data::ContinueText(true, "", 3) == "The game closed to start the campaign. It starts in 3.",
              "no message: the campaign");
        Check(launch_data::ContinueText(false, "", 1) == "The game closed to start multiplayer. It starts in 1.",
              "no message: multiplayer");
        Check(launch_data::HandOverNotice(true, false, known).details.find(
                  "The game could not find or open a game file it needs (MENU_CONTENT_NOT_AVAILABLE).") != std::string::npos,
              "the dialog says it in the same words");

        // The log line.
        Check(launch_data::StoppedLine(known, "", 0) == "the title stopped with an error: MENU_CONTENT_NOT_AVAILABLE",
              "log line without a failed fastfile");
        Check(launch_data::StoppedLine(known, "D:\\seoul.ff", 0.04) ==
                  "the title stopped with an error: MENU_CONTENT_NOT_AVAILABLE; last .ff it could not open: D:\\seoul.ff (0.0 s before)",
              "log line names the last fastfile it could not open");
        Check(launch_data::IsFastfile("D:\\seoul.ff") && launch_data::IsFastfile("update:\\patch_x.FF") &&
                  !launch_data::IsFastfile("D:\\english\\seoul_load.bik") && !launch_data::IsFastfile("ff") &&
                  !launch_data::IsFastfile("D:\\x.ffx"),
              "only .ff names are remembered");
        Check(launch_data::StoppedLine(known, "D:\\seoul.ff", 300) == launch_data::StoppedLine(known, "", 0),
              "a miss from minutes ago is not named");
        Check(launch_data::IsExpectedMiss("D:\\patch_seoul.ff") && launch_data::IsExpectedMiss("D:\\english\\eng_patch_seoul.ff") &&
                  launch_data::IsExpectedMiss("update:\\seoul.ff") && !launch_data::IsExpectedMiss("D:\\seoul.ff"),
              "the optional patch and update names are never blamed");
    }

    // ---- next.txt -----------------------------------------------------------
    {
        Check(launch_data::NextFileText("default.xex", "") == "default.xex\n", "next.txt without an error is what it was");
        Check(launch_data::NextFileText("default.xex", "boom") == "default.xex\nboom\n", "next.txt carries the error on line two");
        launch_data::Next a = launch_data::ParseNextFile("default.xex\n");
        Check(a.xex == "default.xex" && a.error.empty(), "old next.txt parses");
        a = launch_data::ParseNextFile("default_mp.xex\r\nboom\r\n");
        Check(a.xex == "default_mp.xex" && a.error == "boom", "CRLF next.txt with an error parses");
        a = launch_data::ParseNextFile("");
        Check(a.xex.empty() && a.error.empty(), "empty next.txt");
        a = launch_data::ParseNextFile("default.xex");
        Check(a.xex == "default.xex", "no newline at the end");
        a = launch_data::ParseNextFile("default.xex\n" + std::string(900, 'k') + "\n");
        Check(a.error.size() == launch_data::kShown, "a long error line is cut");
        a = launch_data::ParseNextFile(std::string("default.xex\n") + "a\x1b[2Jb\x01" + '\0' + "c");
        Check(a.error == "a?[2Jb??c", "control bytes in next.txt never reach the screen");
        const launch_data::Next round = launch_data::ParseNextFile(launch_data::NextFileText("default.xex", "x y"));
        Check(round.xex == "default.xex" && round.error == "x y", "round trip");
    }

    // ---- Unlock campaign missions -------------------------------------------
    {
        bool sent = false;
        Check(campaign_unlock::Due(true, sent, 3.0) == nullptr && !sent, "not before the menus are up");
        const char* line = campaign_unlock::Due(true, sent, 22.0);
        Check(line && std::strcmp(line, "set mis_cheat 1") == 0 && sent, "the line goes at 22 s");
        Check(campaign_unlock::Due(true, sent, 60.0) == nullptr, "and only once");
        bool off = false;
        Check(campaign_unlock::Due(false, off, 100.0) == nullptr && !off, "switch off: nothing is sent");

        // The switch is its own: unset sends nothing, and "Unlock everything"
        // alone sends nothing either.
        SetEnv("MW2_UNLOCK_ALL", nullptr);
        SetEnv("MW2_UNLOCK_MISSIONS", nullptr);
        Check(!campaign_unlock::Enabled(), "both unset: off");
        SetEnv("MW2_UNLOCK_ALL", "1");
        Check(!campaign_unlock::Enabled(), "Unlock everything alone: off");
        bool all = false;
        Check(campaign_unlock::Due(campaign_unlock::Enabled(), all, 100.0) == nullptr && !all,
              "Unlock everything alone sends nothing");
        SetEnv("MW2_UNLOCK_MISSIONS", "0");
        Check(!campaign_unlock::Enabled(), "the launcher's Off (0) is off");
        SetEnv("MW2_UNLOCK_MISSIONS", "1");
        Check(campaign_unlock::Enabled(), "its own switch turns it on");
        SetEnv("MW2_UNLOCK_ALL", "0");
        bool only = false;
        Check(campaign_unlock::Due(campaign_unlock::Enabled(), only, 100.0) != nullptr && only,
              "the missions switch works without Unlock everything");
    }

    std::printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
