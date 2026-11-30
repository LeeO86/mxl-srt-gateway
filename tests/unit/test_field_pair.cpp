#include "media/field_pair.hpp"

#include <doctest/doctest.h>

#include <climits>
#include <cstdint>
#include <vector>

using namespace srtgw;

namespace
{
constexpr std::int64_t kField = 20000000; // 50 fields/s

using Step = FieldPairer::Step;
} // namespace

TEST_CASE("field pairer: top field first weaves every two fields")
{
    FieldPairer pairer(FieldParity::Top);
    for (int frame = 0; frame < 5; ++frame)
    {
        std::int64_t const pts = frame * 2 * kField;
        CHECK(pairer.push(FieldParity::Top, pts, kField).step == Step::Hold);
        auto const second = pairer.push(FieldParity::Bottom, pts + kField, kField);
        CHECK(second.step == Step::Weave);
        CHECK_FALSE(second.heldDropped);
    }
    CHECK(pairer.dropped() == 0);
}

TEST_CASE("field pairer: bottom field first (source_scan=bff)")
{
    FieldPairer pairer(FieldParity::Bottom);
    CHECK(pairer.first() == FieldParity::Bottom);
    CHECK(pairer.push(FieldParity::Bottom, 0, kField).step == Step::Hold);
    CHECK(pairer.push(FieldParity::Top, kField, kField).step == Step::Weave);
    CHECK(pairer.push(FieldParity::Bottom, 2 * kField, kField).step == Step::Hold);
    CHECK(pairer.push(FieldParity::Top, 3 * kField, kField).step == Step::Weave);
    CHECK(pairer.dropped() == 0);
}

TEST_CASE("field pairer: a stream that starts on a bottom field drops it and locks to top first")
{
    FieldPairer pairer(FieldParity::Top);
    CHECK(pairer.push(FieldParity::Bottom, 0, kField).step == Step::Drop);
    CHECK(pairer.push(FieldParity::Top, kField, kField).step == Step::Hold);
    CHECK(pairer.push(FieldParity::Bottom, 2 * kField, kField).step == Step::Weave);
    CHECK(pairer.push(FieldParity::Top, 3 * kField, kField).step == Step::Hold);
    CHECK(pairer.push(FieldParity::Bottom, 4 * kField, kField).step == Step::Weave);
    CHECK(pairer.dropped() == 1);
}

TEST_CASE("field pairer: a lost field drops the orphan and pairs again")
{
    FieldPairer pairer(FieldParity::Top);
    CHECK(pairer.push(FieldParity::Top, 0, kField).step == Step::Hold);
    // The bottom field at 20 ms is lost: the next top replaces the held one.
    auto const again = pairer.push(FieldParity::Top, 2 * kField, kField);
    CHECK(again.step == Step::Hold);
    CHECK(again.heldDropped);
    CHECK(pairer.push(FieldParity::Bottom, 3 * kField, kField).step == Step::Weave);
    // The top field at 80 ms is lost: the bottom at 100 ms has nothing to pair with.
    CHECK(pairer.push(FieldParity::Bottom, 5 * kField, kField).step == Step::Drop);
    CHECK(pairer.push(FieldParity::Top, 6 * kField, kField).step == Step::Hold);
    CHECK(pairer.push(FieldParity::Bottom, 7 * kField, kField).step == Step::Weave);
    CHECK(pairer.dropped() == 2);
}

TEST_CASE("field pairer: a gap in the timestamps breaks the pair")
{
    FieldPairer pairer(FieldParity::Top);
    CHECK(pairer.push(FieldParity::Top, 0, kField).step == Step::Hold);
    // Bottom, but three field periods later (top and bottom in between lost).
    auto const late = pairer.push(FieldParity::Bottom, 3 * kField, kField);
    CHECK(late.step == Step::Drop);
    CHECK(late.heldDropped);
    // Bottom stamped before its top: not its pair.
    CHECK(pairer.push(FieldParity::Top, 10 * kField, kField).step == Step::Hold);
    CHECK(pairer.push(FieldParity::Bottom, 9 * kField, kField).step == Step::Drop);
    // Unknown timestamps pair by parity.
    CHECK(pairer.push(FieldParity::Top, INT64_MIN, kField).step == Step::Hold);
    CHECK(pairer.push(FieldParity::Bottom, INT64_MIN, kField).step == Step::Weave);
    CHECK(pairer.reset() == false);
    CHECK(pairer.push(FieldParity::Top, 0, kField).step == Step::Hold);
    CHECK(pairer.reset() == true);
}

TEST_CASE("field parity map: put in decode order, taken in output order (B-pictures)")
{
    FieldParityMap map;
    // 90 kHz, 50 fields/s: 1800 ticks per field. Decode order of a field pair GOP with
    // B-pictures: I-top 0, P-bottom 1800, P-top 7200, P-bottom 9000, B-top 3600, B-bottom 5400.
    struct Coded
    {
        std::int64_t pts;
        FieldParity parity;
    };
    std::vector<Coded> const decodeOrder = {{0, FieldParity::Top}, {1800, FieldParity::Bottom}, {7200, FieldParity::Top}, {9000, FieldParity::Bottom},
        {3600, FieldParity::Top}, {5400, FieldParity::Bottom}};
    for (auto const& coded : decodeOrder)
    {
        map.put(coded.pts, coded.parity);
    }
    FieldPairer pairer(FieldParity::Top);
    int woven = 0;
    for (std::int64_t pts = 0; pts <= 9000; pts += 1800)
    {
        FieldParity const parity = map.take(pts);
        CHECK(parity == ((pts / 1800) % 2 == 0 ? FieldParity::Top : FieldParity::Bottom));
        woven += pairer.push(parity, pts * 100000 / 9, kField).step == Step::Weave ? 1 : 0;
    }
    CHECK(woven == 3);
    CHECK(pairer.dropped() == 0);
    // Taken once; a decoder that rounds the PTS by a tick still finds it.
    CHECK(map.take(0) == FieldParity::None);
    map.put(10800, FieldParity::Top);
    CHECK(map.take(10801) == FieldParity::Top);
}

TEST_CASE("woven fields: half the field rate")
{
    int num = 50;
    int den = 1;
    halveRate(&num, &den);
    CHECK((num == 25 && den == 1));
    num = 60000;
    den = 1001;
    halveRate(&num, &den);
    CHECK((num == 30000 && den == 1001));
    num = 25;
    den = 1;
    halveRate(&num, &den);
    CHECK((num == 25 && den == 2));
}

TEST_CASE("field heights: 1080i and 576i fields only")
{
    CHECK(isFieldHeight(540));
    CHECK(isFieldHeight(288));
    CHECK_FALSE(isFieldHeight(1080));
    CHECK_FALSE(isFieldHeight(720));
    CHECK_FALSE(isFieldHeight(576));
}

TEST_CASE("weave: the top field on even rows, the bottom field on odd rows")
{
    // A 4x3 field per parity (as a 4:2:0 plane of a 4x6 frame), with padding in the linesizes.
    int const width = 4;
    int const rows = 3;
    int const fieldLinesize = 8;
    int const frameLinesize = 6;
    std::vector<std::uint8_t> top(static_cast<std::size_t>(fieldLinesize * rows), 0xEE);
    std::vector<std::uint8_t> bottom(static_cast<std::size_t>(fieldLinesize * rows), 0xEE);
    for (int y = 0; y < rows; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            top[static_cast<std::size_t>(y * fieldLinesize + x)] = static_cast<std::uint8_t>(0x10 + y);
            bottom[static_cast<std::size_t>(y * fieldLinesize + x)] = static_cast<std::uint8_t>(0x80 + y);
        }
    }
    std::vector<std::uint8_t> frame(static_cast<std::size_t>(frameLinesize * rows * 2), 0);
    weaveFieldRows(frame.data(), frameLinesize, top.data(), fieldLinesize, width, rows, true);
    weaveFieldRows(frame.data(), frameLinesize, bottom.data(), fieldLinesize, width, rows, false);
    for (int y = 0; y < rows * 2; ++y)
    {
        std::uint8_t const want = static_cast<std::uint8_t>(y % 2 == 0 ? 0x10 + y / 2 : 0x80 + y / 2);
        for (int x = 0; x < width; ++x)
        {
            CHECK(frame[static_cast<std::size_t>(y * frameLinesize + x)] == want);
        }
        // The padding of the frame rows is not written.
        CHECK(frame[static_cast<std::size_t>(y * frameLinesize + width)] == 0);
    }
}

TEST_CASE("parity wait: field pictures without a parity are dropped until one is known")
{
    ParityWait wait;
    CHECK(wait.drop(FieldParity::None, true));
    CHECK(wait.drop(FieldParity::None, true));
    CHECK_FALSE(wait.drop(FieldParity::Top, true));
    CHECK(wait.waited == 2);
    // Once a parity was seen, a picture without one is passed on as before.
    CHECK_FALSE(wait.drop(FieldParity::None, true));
}

TEST_CASE("parity wait: other heights pass, and at most `limit` pictures are dropped")
{
    ParityWait wait;
    CHECK_FALSE(wait.drop(FieldParity::None, false));
    wait.limit = 3;
    CHECK(wait.drop(FieldParity::None, true));
    CHECK(wait.drop(FieldParity::None, true));
    CHECK(wait.drop(FieldParity::None, true));
    // A 540-line progressive stream: passed on after the limit.
    CHECK_FALSE(wait.drop(FieldParity::None, true));
    CHECK(wait.waited == 3);
}
