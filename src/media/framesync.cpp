#include "media/framesync.hpp"

#include <algorithm>
#include <cmath>

namespace srtgw
{
FrameSynchroniser::FrameSynchroniser(std::int64_t latencyNs, std::int64_t holdNs)
    : latencyNs_(latencyNs)
    , holdNs_(holdNs)
{
}

SyncDecision FrameSynchroniser::choose(std::int64_t outputTimeNs, std::vector<SourceFrame> const& available) const
{
    SyncDecision decision;
    if (available.empty())
    {
        decision.slate = true;
        return decision;
    }
    std::int64_t const deadline = outputTimeNs - latencyNs_;
    SourceFrame const* best = nullptr;
    for (auto const& frame : available)
    {
        if (frame.mappedPtsNs <= deadline && (best == nullptr || frame.index > best->index))
        {
            best = &frame;
        }
    }
    if (best == nullptr)
    {
        decision.slate = true;
        return decision;
    }
    if (outputTimeNs - best->mappedPtsNs > holdNs_)
    {
        decision.slate = true;
        return decision;
    }
    if (!hasLast_)
    {
        decision.sourceIndex = best->index;
        return decision;
    }
    if (best->index < lastIndex_)
    {
        decision.sourceIndex = best->index;
        return decision;
    }
    if (best->index <= lastIndex_)
    {
        decision.repeat = true;
        decision.sourceIndex = lastIndex_;
        return decision;
    }
    if (best->index == lastIndex_ + 1)
    {
        decision.sourceIndex = best->index;
        return decision;
    }
    std::int64_t const spaced = lastIndex_ + 2;
    bool const haveSpaced = std::any_of(available.begin(), available.end(), [&](SourceFrame const& frame) {
        return frame.index == spaced && frame.mappedPtsNs <= deadline;
    });
    if (haveSpaced)
    {
        decision.dropped = 1;
        decision.sourceIndex = spaced;
        return decision;
    }
    // The frames after lastIndex_ have already left the buffer. Stepping one frame
    // per output grain would never catch up and would write the slate forever.
    decision.dropped = static_cast<int>(best->index - lastIndex_ - 1);
    decision.sourceIndex = best->index;
    return decision;
}

void FrameSynchroniser::commit(SyncDecision const& decision)
{
    if (decision.slate || decision.sourceIndex < 0)
    {
        return;
    }
    hasLast_ = true;
    lastIndex_ = decision.sourceIndex;
}

void FrameSynchroniser::reset()
{
    hasLast_ = false;
    lastIndex_ = -1;
}

std::int64_t AudioAligner::add(std::int64_t errorNs, std::int64_t lateNs)
{
    resynced = false;
    sumNs += errorNs;
    needNs = std::max(needNs, lateNs);
    if (++count < window)
    {
        return 0;
    }
    std::int64_t const before = holdNs;
    // Audio that is missing from the source is no reason to hold, nor to drop the hold.
    bool const arrived = needNs != INT64_MIN;
    std::int64_t const need = arrived ? std::clamp<std::int64_t>(needNs + marginNs, 0, maxHoldNs) : 0;
    std::int64_t const released = std::max<std::int64_t>(0, holdNs - releaseNs);
    // Beyond stepNs the hold follows the need only when two windows in a row ask for it: one late
    // batch is not held, and a source whose bursts vary does not make it pump.
    bool const bigRise = need > before + stepNs;
    bool const bigDrop = arrived && before > need + stepNs;
    if ((bigRise && rising) || (bigDrop && falling))
    {
        holdNs = need;
    }
    else
    {
        holdNs = bigRise ? released : std::max(need, released);
    }
    rising = bigRise && !rising;
    falling = bigDrop && !falling;
    // The video waits as long as the hold at once (holdNs). Once aligned, the audio follows a rise of
    // up to stepNs with the resampler like any other error (until 1.5.2 it was inserted as silence:
    // a gap of a few ms each time a late burst raised the hold again); a held rise beyond stepNs is
    // inserted at once.
    std::int64_t const attack = std::max<std::int64_t>(0, holdNs - before);
    std::int64_t const mean = sumNs / count - holdNs;
    sumNs = 0;
    needNs = INT64_MIN;
    count = 0;
    if (aligned && mean + attack >= -stepNs && mean + attack <= stepNs)
    {
        if (attack <= stepNs)
        {
            speed = std::clamp(static_cast<double>(mean) / static_cast<double>(horizonNs), -maxSpeed, maxSpeed);
            return 0;
        }
        speed = std::clamp(static_cast<double>(mean + attack) / static_cast<double>(horizonNs), -maxSpeed, maxSpeed);
        resynced = true;
        jumpNs = attack;
        return -attack * 48 / 1000000;
    }
    bool const wasAligned = aligned;
    speed = 0;
    aligned = mean >= -toleranceNs && mean <= toleranceNs;
    if (aligned)
    {
        return 0;
    }
    if (wasAligned)
    {
        resynced = true;
        jumpNs = -mean;
    }
    return mean * 48 / 1000000;
}

std::int64_t PtsMapper::add(std::int64_t sampleNs)
{
    if (!valid || (!started && sampleNs < offsetNs))
    {
        offsetNs = sampleNs;
        valid = true;
    }
    windowMinNs = std::min(windowMinNs, sampleNs);
    if (++count < window)
    {
        return 0;
    }
    std::int64_t const minNs = windowMinNs;
    windowMinNs = INT64_MAX;
    count = 0;
    if (!started)
    {
        started = true;
        offsetNs = minNs;
        return 0;
    }
    std::int64_t const error = minNs - offsetNs;
    if (error > stepNs || error < -stepNs)
    {
        if (++beyond < 2)
        {
            return 0;
        }
        beyond = 0;
        offsetNs = minNs;
        return error;
    }
    beyond = 0;
    offsetNs += std::clamp(error, -slewNs, slewNs);
    return 0;
}

std::int64_t PtsUnwrap::add(std::int64_t value)
{
    if (bits <= 0 || bits >= 63)
    {
        return value;
    }
    std::int64_t const range = std::int64_t{1} << bits;
    if (seen && value < last - range / 2)
    {
        offset += range;
    }
    else if (seen && value > last + range / 2)
    {
        offset -= range;
    }
    seen = true;
    last = value;
    return value + offset;
}

void VideoPhase::add(std::int64_t delayNs, std::int64_t grainNs)
{
    double const sample = static_cast<double>(std::clamp<std::int64_t>(delayNs, 0, grainNs));
    if (!valid || std::fabs(sample - phaseNs) > static_cast<double>(snapNs))
    {
        phaseNs = sample;
        valid = true;
        return;
    }
    phaseNs += (sample - phaseNs) * 0.05;
}

std::int64_t VideoPhase::value(std::int64_t grainNs) const
{
    return valid ? static_cast<std::int64_t>(std::llround(phaseNs)) : grainNs / 2;
}

EgressPicture EgressHold::decide(bool good, std::int64_t nowNs)
{
    if (good)
    {
        haveGood = true;
        lastGoodNs = nowNs;
        return EgressPicture::Source;
    }
    return haveGood && nowNs - lastGoodNs <= holdNs ? EgressPicture::Repeat : EgressPicture::Slate;
}

void EgressHold::reset()
{
    haveGood = false;
}

std::int64_t gapSamples(std::int64_t gapNs)
{
    return gapNs > 2000000 && gapNs < 1000000000 ? gapNs * 48 / 1000000 : 0;
}

std::int64_t mapShiftSamples(std::int64_t stepNs)
{
    return stepNs > 1000000000 ? kClearQueue : stepNs * 48 / 1000000;
}
} // namespace srtgw
