#pragma once

#include "media/field_pair.hpp"

extern "C"
{
#include <libavcodec/avcodec.h>
}

#include <string>

namespace srtgw
{
// Weaves HEVC field pictures (one field per picture) back into frames, between the decoder and
// the format detection, so a 1080i source is detected as 1080i at the frame rate with one field
// order (and not as 540-line pictures at the field rate). Only HEVC; source_scan=progressive
// turns it off, source_scan=bff starts frames on the bottom field.
// The parity is the decoder's flag (CPU: AV_FRAME_FLAG_INTERLACED, TOP_FIELD_FIRST for a top
// field) or, for NVDEC (no flag), the HEVC parser's picture structure of each packet.
class FieldWeaver
{
public:
    FieldWeaver(AVCodecID codec, bool hardware, std::string const& sourceScan, std::string channel);
    ~FieldWeaver();
    FieldWeaver(FieldWeaver const&) = delete;
    FieldWeaver& operator=(FieldWeaver const&) = delete;

    // Each video packet, before it goes to the decoder.
    void packet(AVPacket const* packet);

    enum class Out
    {
        Pass,  // not a field picture: use `frame` as it is
        Held,  // a field kept or dropped: nothing to show (`frame` is unreferenced)
        Woven, // `frame` is now the woven frame (PTS of its first field)
    };
    // `fieldRate`: the stream's picture rate (the field rate for field pictures).
    Out push(AVFrame* frame, AVRational timeBase, AVRational fieldRate);

private:
    bool weave(AVFrame const* first, AVFrame const* second, AVFrame* out);
    bool weaveCuda(AVFrame const* first, AVFrame const* second, AVFrame* out);

    bool enabled_ = false;
    std::string channel_;
    FieldPairer pairer_;
    FieldParityMap parities_;
    ParityWait wait_;
    AVCodecParserContext* parser_ = nullptr;
    AVCodecContext* parserCtx_ = nullptr;
    AVFrame* held_ = nullptr;
    // CUDA frames of the woven size, on the decoder's device.
    AVBufferRef* cudaFrames_ = nullptr;
    bool weaving_ = false;
};
} // namespace srtgw
