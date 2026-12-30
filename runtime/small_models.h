#pragma once
// MW2_SMALL_MODELS=<lines> (model_detail.cpp): a map's own fixed model whose
// bounding sphere would cover fewer lines than that of a 720-line picture is
// not drawn. Off unless asked.
//
// Only a map's fixed models (its static models: props, litter, cables,
// foliage) are asked about. Players, enemies, weapons, vehicles and everything
// a script moves come from other callers of the same function and are never
// left out.
#include <atomic>

namespace small_models
{
    // XModel's bounding radius, a float.
    inline constexpr unsigned kRadiusOffset = 288;
    // The most that can be asked: a tenth of the picture's height.
    inline constexpr double kMost = 72.0;
    // The distance XModelGetLodForDist is handed for the cull is the model's
    // own times 2.1187 times the tangent of half the view's height (the
    // campaign's sub_825D07A0, which keeps that product at 1 or less), over
    // the instance's scale and the weight its map gave it. A sphere of radius
    // r there is 720 * r / (distance * tangent) lines tall.
    inline constexpr double kLines = 720.0 * 2.1187;

    // Whether a model of this radius, at the distance the cull is asked with,
    // covers fewer lines than `least`. A model without a radius is kept.
    inline bool Below(double radius, double distance, double least)
    {
        return radius > 0.0 && distance * least > kLines * radius;
    }

    // While an arm of MW2_PLAY_TURN that does not name `small` lasts, every
    // model is drawn. Written by the ring consumer, read by the title's threads.
    inline std::atomic<bool> g_leftIn{ false };
}
