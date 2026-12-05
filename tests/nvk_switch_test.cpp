// The three NVK driver paths the renderer switches on the Switch
// (runtime/gpu/vulkan/renderer_nvk_switch.h), checked on a PC.
//
//   * The renderer reads and writes three structures of the Mesa patch through
//     weak symbols, by field order and type alone. This reads
//     switch/patches/mesa-mw2nx.patch and fails when a structure there and its
//     mirror here differ in a field's name, order or offset, or in size: the
//     failure that would otherwise show as a counter reading another's number,
//     or as `requested` landing on `off`.
//   * The patch leaves each path off (a `.version = 1` initialiser and nothing
//     else), which is what the key's default is built on.
//   * What a key and its _TURN make of a run: the flag's usual reading, a turn
//     starting with the new behaviour on, `key=0` winning over a turn.
#include "gpu/vulkan/renderer_nvk_switch.h"

#include <cstddef>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifndef AW_NX_PATCH
#error "AW_NX_PATCH: the path of switch/patches/mesa-mw2nx.patch"
#endif

namespace
{
    using namespace vk::nvk_switch;

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    struct Field { std::string type, name; };

    std::string Trim(std::string s)
    {
        const char* space = " \t\r\n";
        const size_t a = s.find_first_not_of(space);
        if (a == std::string::npos) return "";
        return s.substr(a, s.find_last_not_of(space) - a + 1);
    }

    // The patch's lines as they stand after it: the added ones and the context
    // around them (a structure's closing brace is often context), without
    // their first character.
    std::vector<std::string> PatchLines()
    {
        std::ifstream in(AW_NX_PATCH);
        std::vector<std::string> lines;
        for (std::string line; std::getline(in, line);)
            if (!line.empty() && (line[0] == '+' || line[0] == ' ') && line.compare(0, 3, "+++") != 0)
                lines.push_back(line.substr(1));
        return lines;
    }

    // The fields of `struct <name> {` ... `};` as the patch adds it, comments
    // (one line each, in the patch) dropped. Empty when there is no such struct.
    std::vector<Field> Fields(const std::vector<std::string>& lines, const std::string& name)
    {
        std::vector<Field> fields;
        size_t at = 0;
        for (; at < lines.size(); at++)
            if (Trim(lines[at]) == "struct " + name + " {") break;
        for (at++; at < lines.size(); at++)
        {
            std::string line = lines[at];
            if (Trim(line) == "};") break;
            for (size_t c; (c = line.find("/*")) != std::string::npos;)
            {
                const size_t end = line.find("*/", c);
                line.erase(c, end == std::string::npos ? std::string::npos : end + 2 - c);
            }
            line = Trim(line);
            if (line.empty() || line.back() != ';') continue;
            line.pop_back();
            const size_t split = line.find_last_of(" \t");
            if (split == std::string::npos) continue;
            fields.push_back({ Trim(line.substr(0, split)), Trim(line.substr(split + 1)) });
        }
        return fields;
    }

    size_t SizeOf(const std::string& type)
    {
        return type == "int32_t" ? 4 : type == "uint64_t" ? 8 : 0;
    }

    struct Mirror { const char* name; size_t offset; };

#define FIELD(S, f) { #f, offsetof(S, f) }

    // The patch's fields in order, laid out as a C compiler would, against the
    // mirror's offsets and size.
    void Layout(const char* what, const std::vector<std::string>& lines, const std::string& structName,
                const std::vector<Mirror>& mirror, size_t mirrorSize)
    {
        const std::vector<Field> fields = Fields(lines, structName);
        Check(!fields.empty(), std::string(what) + ": struct " + structName + " is in the patch");
        Check(fields.size() == mirror.size(), std::string(what) + ": as many fields as the mirror has");
        size_t offset = 0, widest = 1;
        for (size_t i = 0; i < fields.size() && i < mirror.size(); i++)
        {
            const size_t size = SizeOf(fields[i].type);
            Check(size != 0, std::string(what) + ": " + fields[i].name + " has a type this test knows (" + fields[i].type + ")");
            if (!size) return;
            offset = (offset + size - 1) / size * size;
            widest = size > widest ? size : widest;
            Check(fields[i].name == mirror[i].name, std::string(what) + ": field " + std::to_string(i) + " is " +
                  fields[i].name + " in the patch and " + mirror[i].name + " here");
            Check(offset == mirror[i].offset, std::string(what) + ": " + fields[i].name + " is at " +
                  std::to_string(offset) + " in the patch and " + std::to_string(mirror[i].offset) + " here");
            offset += size;
        }
        offset = (offset + widest - 1) / widest * widest;
        Check(offset == mirrorSize, std::string(what) + ": " + std::to_string(offset) + " bytes in the patch, " +
              std::to_string(mirrorSize) + " here");
    }

    // `struct <name> <name> = {` ... `};`: what the patch initialises.
    std::string Initialiser(const std::vector<std::string>& lines, const std::string& name)
    {
        std::string text;
        for (size_t at = 0; at < lines.size(); at++)
        {
            if (Trim(lines[at]).rfind("struct " + name + " " + name + " = {", 0) != 0) continue;
            for (at++; at < lines.size() && Trim(lines[at]) != "};"; at++) text += Trim(lines[at]) + "\n";
            return text;
        }
        return "<none>";
    }

    void Layouts()
    {
        const std::vector<std::string> lines = PatchLines();
        Check(lines.size() > 1000, "the patch was read");
        Layout("vk_bo2_copy_state", lines, "vk_bo2_copy_state",
               { FIELD(StateCopy, version), FIELD(StateCopy, requested), FIELD(StateCopy, off), FIELD(StateCopy, padding),
                 FIELD(StateCopy, copies), FIELD(StateCopy, no_hashes), FIELD(StateCopy, bits_copied),
                 FIELD(StateCopy, bits_skipped), FIELD(StateCopy, checked), FIELD(StateCopy, mismatches),
                 FIELD(StateCopy, pipelines) },
               sizeof(StateCopy));
        Layout("nvk_bo2_copies", lines, "nvk_bo2_copies",
               { FIELD(Copies, version), FIELD(Copies, engine), FIELD(Copies, uploads_engine),
                 FIELD(Copies, regions_engine), FIELD(Copies, uploads_meta), FIELD(Copies, regions_meta),
                 FIELD(Copies, copies_engine), FIELD(Copies, copies_meta) },
               sizeof(Copies));
        Layout("nvk_bo2_kind_views", lines, "nvk_bo2_kind_views",
               { FIELD(KindViews, version), FIELD(KindViews, enabled), FIELD(KindViews, views_created),
                 FIELD(KindViews, views_freed), FIELD(KindViews, view_bytes), FIELD(KindViews, binds_view),
                 FIELD(KindViews, binds_own), FIELD(KindViews, failures) },
               sizeof(KindViews));

        // Off in the patch: the renderer's `Decide` is what turns a path on.
        Check(Initialiser(lines, "vk_bo2_copy_state") == ".version = 1,\n",
              "vk_bo2_copy_state starts at version 1 and requested 0: " + Initialiser(lines, "vk_bo2_copy_state"));
        Check(Initialiser(lines, "nvk_bo2_copies") == ".version = 1,\n",
              "nvk_bo2_copies starts at version 1 and engine 0: " + Initialiser(lines, "nvk_bo2_copies"));
        Check(Initialiser(lines, "nvk_bo2_kind_views") == ".version = 1,\n.enabled = 0,\n",
              "nvk_bo2_kind_views starts at version 1, enabled 0: " + Initialiser(lines, "nvk_bo2_kind_views"));

        // The copy engine's bit for image-to-image copies is the one the patch tests.
        std::string all;
        for (const std::string& line : lines) all += line + "\n";
        Check(all.find("nvk_bo2_engine(2)") != std::string::npos &&
              kImageCopies == 2, "image-to-image copies are bit 1 (engine 2) in the patch");
        Check(all.find("nvk_bo2_engine(1)") != std::string::npos, "texture uploads are bit 0 (engine 1) in the patch");
    }

    void Decisions()
    {
        // The contract: a new behaviour is off until a console run has shown it, and the three switches
        // all take their default from this one constant: an unset key is off, and a key of 1 turns it on.
        Check(!kOnByDefault, "none of the three paths is on by default");
        Plan def = Decide(nullptr, nullptr, kOnByDefault);
        Check(!def.on && !def.turn, "an unset key is off");
        def = Decide("1", nullptr, kOnByDefault);
        Check(def.on, "a key of 1 is on");
        // Unset: the default, no turn.
        Plan p = Decide(nullptr, nullptr, true);
        Check(p.on && !p.turn && !p.ignored, "unset, on by default: on");
        p = Decide(nullptr, nullptr, false);
        Check(!p.on && !p.turn && !p.ignored, "unset, off by default: off");
        // The flag's usual reading.
        p = Decide("0", nullptr, true);
        Check(!p.on && !p.turn, "0 turns a default-on path off");
        p = Decide("1", nullptr, false);
        Check(p.on && !p.turn, "1 turns a default-off path on");
        p = Decide("yes", nullptr, false);
        Check(p.on, "anything but 0 is on (env.h)");
        p = Decide("00", nullptr, false);
        Check(p.on, "only the text \"0\" is off");
        // A turn starts with the new behaviour on, whatever the default.
        p = Decide(nullptr, "600", false);
        Check(p.on && p.turn == 600 && !p.ignored, "a turn on a default-off path starts on");
        p = Decide(nullptr, "600", true);
        Check(p.on && p.turn == 600, "a turn on a default-on path starts on");
        p = Decide("1", "300", false);
        Check(p.on && p.turn == 300, "key=1 with a turn");
        // key=0 wins, and the turn says it was ignored.
        p = Decide("0", "600", true);
        Check(!p.on && !p.turn && p.ignored, "key=0 keeps it off and ignores the turn");
        // A turn that is not a positive number is none.
        p = Decide(nullptr, "0", false);
        Check(!p.on && !p.turn && !p.ignored, "a turn of 0 is none");
        p = Decide(nullptr, "abc", true);
        Check(p.on && !p.turn && !p.ignored, "a turn that is not a number is none");
        p = Decide("0", "0", true);
        Check(!p.on && !p.turn && !p.ignored, "key=0 and turn 0: off, nothing ignored");
    }
}

int main()
{
    Layouts();
    Decisions();
    std::printf("nvk-switch: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
