// MW2_PLAY_TURN=<world frames>: the graphics chip's levers take turns inside
// one launch, so each is measured against the others on the same stretch of
// play rather than across launches that never play the same seconds twice.
//
// MW2_PLAY_ARMS=<arm>,<arm>,... names the turns, in order; an arm is levers
// joined by '+', or `base` for none:
//   cull   whole draws outside the view are not made (MW2_VIEW_CULL)
//   table  the frame goes to the screen through the display's colour table in
//          one pass (MW2_CHIP_CUTS=table)
//   depth  a depth clear nothing was drawn into is left out (MW2_CHIP_CUTS=depth)
//   post   the title's scene draws into its frame at the scene's size
//          (MW2_POST_SCENE)
//   all    every one of them
//   outputs  a vertex shader writes the outputs its pixel shader reads and no
//            others (MW2_LEAN_VS=outputs)
//   window   and applies no window transform where the viewport's is on
//            (MW2_LEAN_VS=window)
//   lean     both of those (MW2_LEAN_VS=1)
//   nothing  a diagnostic: the world's vertex shaders do nothing and put
//            every vertex outside the view (MW2_LEAN_VS=nothing)
// Unset: base,cull,table+depth,post,all. Each second's report line names the
// arm (`arm cull`, ...) and each turn's end writes a line, so a table can be
// made of the seconds of each arm. With MW2_PLAY_TURN unset nothing here runs
// and every lever is its own key's.
#include "renderer_state.h"
#include "../draw_cuts.h"
#include "../../env.h"
#include "../../log.h"
#include "../../report.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#ifdef MW2_HAVE_VULKAN

namespace vk::renderer::detail
{
    namespace
    {
        struct PlayArm
        {
            std::string name;     // what the report's lines say
            uint32_t levers = 0;
        };

        struct PlayTurn
        {
            bool read = false;
            unsigned turn = 0, frames = 0;
            uint32_t wanted = 0;  // every lever an arm names
            std::vector<PlayArm> arms;
            size_t arm = 0;
            bool said = false;
        } t;

        uint32_t LeverOf(const std::string& word)
        {
            if (word == "cull") return kPlayCull;
            if (word == "table") return kPlayTable;
            if (word == "depth") return kPlayDepth;
            if (word == "post") return kPlayPost;
            if (word == "all") return kPlayCull | kPlayTable | kPlayDepth | kPlayPost;
            if (word == "outputs") return kPlayOutputs;
            if (word == "window") return kPlayWindow;
            if (word == "lean") return kPlayOutputs | kPlayWindow;
            if (diag::kOn && word == "nothing") return kPlayNothing;
            return 0;
        }

        void Read()
        {
            if (t.read) return;
            t.read = true;
            t.turn = unsigned(env::Number("MW2_PLAY_TURN"));
            if (!t.turn) return;
            const char* list = env::Text("MW2_PLAY_ARMS");
            const std::string arms = list && *list ? list : "base,cull,table+depth,post,all";
            size_t at = 0;
            while (at <= arms.size())
            {
                const size_t end = std::min(arms.find(',', at), arms.size());
                const std::string name = arms.substr(at, end - at);
                PlayArm arm{ "arm " + name, 0 };
                bool known = !name.empty();
                for (size_t from = 0; from <= name.size() && known;)
                {
                    const size_t plus = std::min(name.find('+', from), name.size());
                    const std::string word = name.substr(from, plus - from);
                    const uint32_t lever = LeverOf(word);
                    if (word != "base" && !lever) known = false;
                    arm.levers |= lever;
                    from = plus + 1;
                }
                if (known) t.arms.push_back(arm);
                else if (!name.empty()) LOGW("renderer: MW2_PLAY_ARMS: %s is not base, cull, table, depth, post, all, outputs, window or lean, joined by +", name.c_str());
                at = end + 1;
            }
            if (t.arms.empty()) { t.turn = 0; return; }
            for (const PlayArm& arm : t.arms) t.wanted |= arm.levers;
            std::string names;
            for (const PlayArm& arm : t.arms) names += (names.empty() ? "" : ", ") + arm.name.substr(4);
            LOGI("renderer: MW2_PLAY_TURN: the chip's levers take turns every %u world frames: %s", t.turn,
                 names.c_str());
        }

        void Take(const PlayArm& arm)
        {
            ViewCullSet((arm.levers & kPlayCull) != 0);
            PostSceneSet((arm.levers & kPlayPost) != 0);
            gpu::chip_cuts::g_now.store(((arm.levers & kPlayTable) ? gpu::chip_cuts::kTable : 0u) |
                                        ((arm.levers & kPlayDepth) ? gpu::chip_cuts::kDepth : 0u),
                                        std::memory_order_relaxed);
            LeanFormsSet(((arm.levers & kPlayOutputs) ? kLeanOutputs : 0u) |
                         ((arm.levers & kPlayWindow) ? kLeanWindow : 0u) |
                         ((arm.levers & kPlayNothing) ? kLeanNothing : 0u));
            PassTimesArm(arm.name.c_str());
            report::Variant(arm.name.c_str());
        }
    }

    bool PlayTurnWants(uint32_t lever)
    {
        Read();
        return t.turn && (t.wanted & lever);
    }

    void PlayTurnFrame(bool world)
    {
        Read();
        if (!t.turn || !world) return;
        if (!t.said)
        {
            t.said = true;
            Take(t.arms[t.arm]);
        }
        if (++t.frames < t.turn) return;
        t.frames = 0;
        LOGI("renderer: a turn of %s to frame %llu", t.arms[t.arm].name.c_str(), (unsigned long long)g.frames);
        t.arm = (t.arm + 1) % t.arms.size();
        Take(t.arms[t.arm]);
    }
}

#endif  // MW2_HAVE_VULKAN
