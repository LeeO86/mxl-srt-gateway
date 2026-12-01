#pragma once

#include <cstdint>
#include <map>

// HEVC can code interlaced video as one field per picture (VUI field_seq_flag, e.g. the
// Haivision Makito X4 at 1080i: 1920x540 pictures at 50/s). FFmpeg's decoders output each
// field as its own picture. This is the FFmpeg-free part of putting them back into frames
// (media/field_weaver.hpp does the frames).
namespace srtgw
{
enum class FieldParity
{
    None,
    Top,
    Bottom,
};

// Pairs fields into frames. A frame starts on `first` (top unless source_scan=bff); its second
// field has the other parity and comes about one field period later. Anything else is an orphan
// and dropped: a field of the wrong parity with nothing held (a stream starting on a bottom
// field), or a held field that gets no partner (same parity twice, a gap, a lost field).
class FieldPairer
{
public:
    enum class Step
    {
        Hold,  // keep this field: the first of a frame
        Weave, // this field and the held one are a frame
        Drop,  // drop this field
    };
    struct Result
    {
        Step step = Step::Drop;
        // The held field was dropped (before this field was held or dropped).
        bool heldDropped = false;
    };

    explicit FieldPairer(FieldParity first = FieldParity::Top);

    // `ptsNs`: INT64_MIN when unknown (then only the parity counts); `fieldNs`: field period.
    Result push(FieldParity parity, std::int64_t ptsNs, std::int64_t fieldNs);
    // Drops the held field, if any (the stream is no longer field coded).
    bool reset();
    [[nodiscard]] FieldParity first() const { return first_; }
    [[nodiscard]] std::uint64_t dropped() const { return dropped_; }

private:
    FieldParity first_;
    bool holding_ = false;
    std::int64_t heldPts_ = 0;
    std::uint64_t dropped_ = 0;
};

// The parity of each coded field by its PTS, for decoders that do not flag it (NVDEC): put in
// decode order, taken in output order (B-pictures reorder). Keeps the last 64.
class FieldParityMap
{
public:
    void put(std::int64_t pts, FieldParity parity);
    // The parity at `pts` (or one tick off: time base round trips); None when not known.
    FieldParity take(std::int64_t pts);

private:
    std::map<std::int64_t, FieldParity> map_;
};

// NVDEC: the HEVC parser knows a field's parity only once it has the stream's SPS, so after a
// join into a running stream the first field pictures come without one. Passed on as pictures,
// they made the engine build a plan for 540-line video at the field rate; the first time in a
// process that also compiled the CUDA scaler for about 9 s, and the backlog after it gave
// resyncs and about 600 drops (1.5.3). Such pictures are dropped until a parity is known, at
// most `limit` of them: a stream of 540-line progressive pictures then starts that much later.
struct ParityWait
{
    int limit = 50;
    int waited = 0;
    bool known = false;

    // `fieldHeight`: the picture is as high as a field. true: drop the picture.
    [[nodiscard]] bool drop(FieldParity parity, bool fieldHeight);
};

// The frame rate of fields woven in pairs: half the field rate (50 -> 25, 60000/1001 -> 30000/1001).
void halveRate(int* num, int* den);

// A field of a known interlaced raster: 540 rows (1080i) or 288 rows (576i).
bool isFieldHeight(int height);

// One field's rows into every other row of a frame: rows 0, 2, 4 ... for the top field,
// 1, 3, 5 ... for the bottom one. `rows` is the field's row count in this plane.
void weaveFieldRows(std::uint8_t* frame, int frameLinesize, std::uint8_t const* field, int fieldLinesize, int rowBytes, int rows, bool top);
} // namespace srtgw
