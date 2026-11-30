#include "media/field_pair.hpp"

#include <climits>
#include <cstring>

namespace srtgw
{
FieldPairer::FieldPairer(FieldParity first)
    : first_(first == FieldParity::Bottom ? FieldParity::Bottom : FieldParity::Top)
{
}

FieldPairer::Result FieldPairer::push(FieldParity parity, std::int64_t ptsNs, std::int64_t fieldNs)
{
    Result result;
    if (holding_)
    {
        // The second field: the other parity, later by about a field period (up to 1.5).
        bool const timed = ptsNs == INT64_MIN || heldPts_ == INT64_MIN || (ptsNs > heldPts_ && ptsNs - heldPts_ <= fieldNs + fieldNs / 2);
        holding_ = false;
        if (parity != first_ && timed)
        {
            result.step = Step::Weave;
            return result;
        }
        result.heldDropped = true;
        ++dropped_;
    }
    if (parity == first_)
    {
        holding_ = true;
        heldPts_ = ptsNs;
        result.step = Step::Hold;
        return result;
    }
    ++dropped_;
    result.step = Step::Drop;
    return result;
}

bool FieldPairer::reset()
{
    bool const had = holding_;
    if (had)
    {
        ++dropped_;
    }
    holding_ = false;
    return had;
}

void FieldParityMap::put(std::int64_t pts, FieldParity parity)
{
    map_[pts] = parity;
    while (map_.size() > 64)
    {
        map_.erase(map_.begin());
    }
}

FieldParity FieldParityMap::take(std::int64_t pts)
{
    for (std::int64_t const key : {pts, pts - 1, pts + 1})
    {
        if (auto const found = map_.find(key); found != map_.end())
        {
            FieldParity const parity = found->second;
            map_.erase(found);
            return parity;
        }
    }
    return FieldParity::None;
}

void halveRate(int* num, int* den)
{
    if (*num % 2 == 0)
    {
        *num /= 2;
    }
    else
    {
        *den *= 2;
    }
}

bool ParityWait::drop(FieldParity parity, bool fieldHeight)
{
    if (parity != FieldParity::None)
    {
        known = true;
        return false;
    }
    if (known || !fieldHeight || waited >= limit)
    {
        return false;
    }
    ++waited;
    return true;
}

bool isFieldHeight(int height)
{
    return height == 540 || height == 288;
}

void weaveFieldRows(std::uint8_t* frame, int frameLinesize, std::uint8_t const* field, int fieldLinesize, int rowBytes, int rows, bool top)
{
    std::uint8_t* row = frame + (top ? 0 : frameLinesize);
    for (int y = 0; y < rows; ++y)
    {
        std::memcpy(row, field, static_cast<std::size_t>(rowBytes));
        row += 2 * static_cast<std::ptrdiff_t>(frameLinesize);
        field += fieldLinesize;
    }
}
} // namespace srtgw
