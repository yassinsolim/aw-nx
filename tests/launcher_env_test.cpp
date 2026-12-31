// The Switch launcher's .env (switch/launcher/env_file.h), which it writes at
// every start of the game and at every change of a setting: the player's
// name, the relay's password and every choice are in it. A write that does
// not finish -- the console losing power, or the SD card full -- must leave
// the settings as they were, and a write stopped between its renames must be
// found again. A file the size limit (RLIMIT_FSIZE) stops part-way stands in
// for both: the launcher's write gets the same short write either way.
#include "env_file.h"
#include "launch_file.h"

#include <sys/resource.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{
    int failures = 0;
    int checks = 0;

    void Check(bool ok, const char* what)
    {
        checks++;
        if (!ok) { std::printf("FAIL: %s\n", what); failures++; }
    }

    bool Exists(const std::string& path)
    {
        struct stat st{};
        return stat(path.c_str(), &st) == 0;
    }

    void Limit(rlim_t bytes)
    {
        rlimit limit{};
        getrlimit(RLIMIT_FSIZE, &limit);
        limit.rlim_cur = bytes;
        setrlimit(RLIMIT_FSIZE, &limit);
    }
}

int main()
{
    char base[] = "/tmp/launcher-env-XXXXXX";
    if (!mkdtemp(base)) { std::printf("no temporary folder\n"); return 1; }
    const std::string folder = std::string(base) + "/aw-nx";
    const std::string path = folder + "/.env";
    // Past the size limit a write fails with EFBIG instead of the process
    // being stopped.
    std::signal(SIGXFSZ, SIG_IGN);

    launcher::Env env;
    env.Set("MW2_NAME", "Player");
    env.Set("MW2_SERVER_PASSWORD", "secret");
    env.Set("AWNX_MULTIPLAYER", "auto");
    Check(env.Save(folder.c_str(), path.c_str()), "a save into a new folder");
    launcher::Env back;
    back.Load(path.c_str());
    Check(back.lines == env.lines, "and it is read back");
    Check(!Exists(path + ".tmp"), "and leaves no temporary");

    // A line longer than a read of fgets (1023 characters): a value
    // pasted from elsewhere, a relay's address among them. The whole line
    // comes back as one, and a save hands the whole value back.
    launcher::Env savedLong;
    {
        launcher::Env longLine = env;
        const std::string address = "relay.example.com/" + std::string(1100, 'x');
        longLine.Set("MW2_SERVER", address);
        Check(longLine.Save(folder.c_str(), path.c_str()), "a long value is saved");
        launcher::Env whole;
        whole.Load(path.c_str());
        Check(whole.lines.size() == longLine.lines.size() && whole.Get("MW2_SERVER", "") == address,
              "a line longer than a read of fgets is read whole");
        Check(whole.lines.size() > 0 && whole.lines[0].size() < 1024,
              "and it is one line, not two");
        whole.Set("MW2_NAME", "Again");
        Check(whole.Save(folder.c_str(), path.c_str()), "and the next save is made");
        launcher::Env after;
        after.Load(path.c_str());
        Check(after.Get("MW2_SERVER", "") == address, "and the long value is kept");
        Check(after.lines.size() == whole.lines.size(), "with no stray half line beside it");
        savedLong = whole;
    }

    // A save that cannot finish: the SD card full, or the power gone part-way.
    // The card is limited after the whole first save and the long line, whose
    // file is still on the card.
    launcher::Env longer = savedLong;
    longer.Set("MW2_LOG_FILE", std::string(400, 'x'));
    Limit(32);
    const bool saved = longer.Save(folder.c_str(), path.c_str());
    Limit(RLIM_INFINITY);
    Check(!saved, "a save cut short says so");
    back.Load(path.c_str());
    Check(back.lines == savedLong.lines, "and the settings are as they were");
    Check(back.Get("MW2_NAME", "") == "Again", "the name among them");

    // Stopped between the renames: the settings only in the backup, as the
    // atomic write leaves them for that moment.
    std::remove((path + ".bak").c_str());
    if (std::rename(path.c_str(), (path + ".bak").c_str()) == 0)
    {
        back.Load(path.c_str());
        Check(back.lines == savedLong.lines, "a save stopped between its renames is read from the backup");
        env.Set("AWNX_FOV", "90");
        Check(env.Save(folder.c_str(), path.c_str()), "and the next save is made");
        // The backup was the only copy: that save must not have removed it
        // before its own file was in place, or losing power then too would
        // leave no settings at all. It is still there afterwards.
        launcher::Env kept;
        kept.Load((path + ".bak").c_str());
        Check(kept.Get("MW2_SERVER", "").rfind("relay.example.com/", 0) == 0,
              "and the backup, the only copy until then, was not removed first");
        back.Load(path.c_str());
        Check(back.Get("AWNX_FOV", "") == "90" && back.Get("MW2_NAME", "") == "Player",
              "and holds all of it");
    }
    else Check(false, "the backup could be made for the test");

    // Start saves too, and the game reads .env when it starts: a save that
    // is not made must come back as a message for the player (the launcher
    // stays on its screen and shows it) with the settings on the card as they
    // were, not as nothing.
    {
        launcher::Env before;
        before.Load(path.c_str());
        launcher::Env started = before;
        started.Set("MW2_LOG_FILE", std::string(400, 'y'));
        started.Set("MW2_REPORT", "1");
        Limit(32);
        const std::string refused = launcher::SaveForStart(started, folder.c_str(), path.c_str());
        Limit(RLIM_INFINITY);
        Check(!refused.empty(), "a start whose save was cut short is told to the player");
        Check(refused.find(path) != std::string::npos, "and names the file");
        back.Load(path.c_str());
        Check(back.lines == before.lines, "and the settings on the card are as they were");
        Check(launcher::SaveForStart(started, folder.c_str(), path.c_str()).empty(), "a start whose save is made says nothing");
        back.Load(path.c_str());
        Check(back.lines == started.lines, "and the game finds what the start set");
    }

    // launchdata.bin, which Exo Zombies is started with: a write the card
    // cannot take must be told, and must not leave an empty or short file
    // for the game to take for the whole launch data (it would then start the
    // plain multiplayer, as if the player had chosen that).
    {
        const std::string launch = folder + "/launchdata.bin";
        std::vector<uint8_t> data(0x3F8, 0);
        data[3] = 0x0B;
        data[0x3D8 + 3] = 0x05;
        Limit(100);
        const bool refused = launcher::WriteLaunchData(launch.c_str(), data);
        Limit(RLIM_INFINITY);
        Check(!refused, "launch data the card could not take is told");
        struct stat st{};
        Check(stat(launch.c_str(), &st) != 0 || st.st_size == off_t(data.size()), "and no short file is left for the game");
        Check(!Exists(launch + ".tmp"), "nor a temporary");
        Check(launcher::WriteLaunchData(launch.c_str(), data), "launch data is written");
        FILE* file = std::fopen(launch.c_str(), "rb");
        std::vector<uint8_t> back2(data.size() + 1, 0xFF);
        const size_t got = file ? std::fread(back2.data(), 1, back2.size(), file) : 0;
        if (file) std::fclose(file);
        back2.resize(got);
        Check(back2 == data, "whole");
        Check(launcher::WriteLaunchData(launch.c_str(), data), "and written again over the first");
        Check(!launcher::LaunchDataNotSaved(launch.c_str()).empty() &&
              launcher::LaunchDataNotSaved(launch.c_str()).find(launch) != std::string::npos, "the message names the file");
    }

    // A .env a player saved on a PC with "UTF-8 with BOM" starts with the
    // three bytes EF BB BF. Its first line is a setting like any other.
    {
        const std::string marked = folder + "/marked.env";
        FILE* file = std::fopen(marked.c_str(), "wb");
        if (file)
        {
            std::fputs("\xEF\xBB\xBF" "MW2_NAME=Marked\r\nAWNX_FOV=90\r\n", file);
            std::fclose(file);
        }
        launcher::Env bom;
        bom.Load(marked.c_str());
        Check(bom.Get("AWNX_FOV", "") == "90", "a file with a byte order mark: the second line is read");
        Check(bom.Get("MW2_NAME", "") == "Marked", "and the first, which the mark is in front of");
        Check(bom.Save(folder.c_str(), marked.c_str()), "it is saved");
        launcher::Env again;
        again.Load(marked.c_str());
        Check(again.lines == bom.lines && again.Get("MW2_NAME", "") == "Marked", "and read back the same");
    }

    if (std::system((std::string("rm -rf '") + base + "'").c_str()) != 0) std::printf("the temporary folder %s stays\n", base);
    std::printf("%d of %d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
