#include "media/field_weaver.hpp"

#include "util/logging.hpp"

#if SRTGW_WITH_CUDA_CONVERT
// The loader defines the driver types (see cuda_convert.cpp).
#include <ffnvcodec/dynlink_loader.h>
#endif

extern "C"
{
#include <libavutil/hwcontext.h>
#if SRTGW_WITH_CUDA_CONVERT
#include <libavutil/hwcontext_cuda.h>
#endif
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
}

#include <climits>
#include <utility>

namespace srtgw
{
namespace
{
FieldParity firstParity(std::string const& sourceScan)
{
    return sourceScan == "bff" ? FieldParity::Bottom : FieldParity::Top;
}

// Rows of `plane` for a picture `height` rows high.
int planeRows(AVPixFmtDescriptor const* desc, int plane, int height)
{
    return plane == 0 ? height : AV_CEIL_RSHIFT(height, desc->log2_chroma_h);
}

#if SRTGW_WITH_CUDA_CONVERT
CudaFunctions* cudaDriver()
{
    static CudaFunctions* const loaded = [] {
        CudaFunctions* functions = nullptr;
        return cuda_load_functions(&functions, nullptr) == 0 ? functions : nullptr;
    }();
    return loaded;
}
#endif
} // namespace

FieldWeaver::FieldWeaver(AVCodecID codec, bool hardware, std::string const& sourceScan, std::string channel)
    : enabled_(codec == AV_CODEC_ID_HEVC && sourceScan != "progressive")
    , channel_(std::move(channel))
    , pairer_(firstParity(sourceScan))
    , held_(av_frame_alloc())
{
    if (enabled_ && hardware)
    {
        // NVDEC does not flag field pictures: the parser reads the picture timing SEI.
        parser_ = av_parser_init(AV_CODEC_ID_HEVC);
        parserCtx_ = avcodec_alloc_context3(nullptr);
        if (parser_ != nullptr)
        {
            parser_->flags |= PARSER_FLAG_COMPLETE_FRAMES;
        }
    }
}

FieldWeaver::~FieldWeaver()
{
    av_parser_close(parser_);
    avcodec_free_context(&parserCtx_);
    av_frame_free(&held_);
    av_buffer_unref(&cudaFrames_);
}

void FieldWeaver::packet(AVPacket const* packet)
{
    if (parser_ == nullptr || parserCtx_ == nullptr || packet->pts == AV_NOPTS_VALUE)
    {
        return;
    }
    std::uint8_t* out = nullptr;
    int outSize = 0;
    av_parser_parse2(parser_, parserCtx_, &out, &outSize, packet->data, packet->size, packet->pts, packet->dts, packet->pos);
    FieldParity parity = FieldParity::None;
    if (parser_->picture_structure == AV_PICTURE_STRUCTURE_TOP_FIELD)
    {
        parity = FieldParity::Top;
    }
    else if (parser_->picture_structure == AV_PICTURE_STRUCTURE_BOTTOM_FIELD)
    {
        parity = FieldParity::Bottom;
    }
    parities_.put(packet->pts, parity);
}

FieldWeaver::Out FieldWeaver::push(AVFrame* frame, AVRational timeBase, AVRational fieldRate)
{
    if (!enabled_)
    {
        return Out::Pass;
    }
    FieldParity parity = FieldParity::None;
    if (parser_ != nullptr)
    {
        parity = parities_.take(frame->pts);
        if (wait_.drop(parity, isFieldHeight(frame->height)))
        {
            av_frame_unref(frame);
            if (wait_.waited == wait_.limit)
            {
                // From the next picture on they are passed on as pictures.
                log::warn("field_parity_unknown", {{"channel", channel_}, {"dropped", std::to_string(wait_.waited)}});
            }
            return Out::Held;
        }
    }
    else if ((frame->flags & AV_FRAME_FLAG_INTERLACED) != 0)
    {
        parity = (frame->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST) != 0 ? FieldParity::Top : FieldParity::Bottom;
    }
    if (parity == FieldParity::None || !isFieldHeight(frame->height))
    {
        if (pairer_.reset())
        {
            av_frame_unref(held_);
        }
        if (weaving_)
        {
            weaving_ = false;
            log::info("field_weave_stopped", {{"channel", channel_}});
        }
        return Out::Pass;
    }
    std::int64_t const ptsNs = frame->pts == AV_NOPTS_VALUE ? INT64_MIN : av_rescale_q(frame->pts, timeBase, AVRational{1, 1000000000});
    std::int64_t const fieldNs = fieldRate.num > 0 && fieldRate.den > 0 ? av_rescale(1000000000LL, fieldRate.den, fieldRate.num) : 20000000;
    auto const result = pairer_.push(parity, ptsNs, fieldNs);
    if (result.heldDropped || result.step == FieldPairer::Step::Drop)
    {
        log::debug("field_dropped", {{"channel", channel_}, {"dropped", std::to_string(pairer_.dropped())}});
    }
    if (result.heldDropped)
    {
        av_frame_unref(held_);
    }
    if (result.step == FieldPairer::Step::Hold)
    {
        av_frame_move_ref(held_, frame);
        return Out::Held;
    }
    if (result.step == FieldPairer::Step::Drop)
    {
        av_frame_unref(frame);
        return Out::Held;
    }
    AVFrame* woven = av_frame_alloc();
    bool const ok = woven != nullptr && weave(held_, frame, woven);
    av_frame_unref(held_);
    av_frame_unref(frame);
    if (!ok)
    {
        av_frame_free(&woven);
        return Out::Held;
    }
    av_frame_move_ref(frame, woven);
    av_frame_free(&woven);
    if (!weaving_)
    {
        weaving_ = true;
        log::info("field_weave_started", {{"channel", channel_}, {"first_field", pairer_.first() == FieldParity::Top ? "top" : "bottom"},
                                             {"field_height", std::to_string(frame->height / 2)}, {"nvdec", parser_ != nullptr ? "true" : "false"},
                                             {"waited", std::to_string(wait_.waited)}});
    }
    return Out::Woven;
}

bool FieldWeaver::weave(AVFrame const* first, AVFrame const* second, AVFrame* out)
{
    bool const top = pairer_.first() == FieldParity::Top;
    AVFrame* downloaded[2] = {nullptr, nullptr};
    if (first->format == AV_PIX_FMT_CUDA)
    {
        if (weaveCuda(first, second, out))
        {
            av_frame_copy_props(out, first);
        }
        else
        {
            // No CUDA copy: weave in host memory (the adapter then runs on the CPU).
            av_frame_unref(out);
            bool ok = true;
            for (int i = 0; i < 2 && ok; ++i)
            {
                AVFrame const* field = i == 0 ? first : second;
                downloaded[i] = av_frame_alloc();
                ok = downloaded[i] != nullptr && av_hwframe_transfer_data(downloaded[i], field, 0) >= 0 && av_frame_copy_props(downloaded[i], field) >= 0;
            }
            ok = ok && weave(downloaded[0], downloaded[1], out);
            av_frame_free(&downloaded[0]);
            av_frame_free(&downloaded[1]);
            return ok;
        }
    }
    else
    {
        auto const* desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(first->format));
        if (desc == nullptr || (desc->flags & AV_PIX_FMT_FLAG_HWACCEL) != 0 || first->format != second->format || first->width != second->width ||
            first->height != second->height)
        {
            return false;
        }
        out->format = first->format;
        out->width = first->width;
        out->height = first->height * 2;
        if (av_frame_get_buffer(out, 0) < 0)
        {
            return false;
        }
        int const planes = av_pix_fmt_count_planes(static_cast<AVPixelFormat>(first->format));
        for (int plane = 0; plane < planes; ++plane)
        {
            int const rowBytes = av_image_get_linesize(static_cast<AVPixelFormat>(first->format), first->width, plane);
            int const rows = planeRows(desc, plane, first->height);
            weaveFieldRows(out->data[plane], out->linesize[plane], first->data[plane], first->linesize[plane], rowBytes, rows, top);
            weaveFieldRows(out->data[plane], out->linesize[plane], second->data[plane], second->linesize[plane], rowBytes, rows, !top);
        }
        av_frame_copy_props(out, first);
    }
    out->flags |= AV_FRAME_FLAG_INTERLACED;
    if (top)
    {
        out->flags |= AV_FRAME_FLAG_TOP_FIELD_FIRST;
    }
    else
    {
        out->flags &= ~AV_FRAME_FLAG_TOP_FIELD_FIRST;
    }
    return true;
}

bool FieldWeaver::weaveCuda(AVFrame const* first, AVFrame const* second, AVFrame* out)
{
#if SRTGW_WITH_CUDA_CONVERT
    CudaFunctions* cu = cudaDriver();
    if (cu == nullptr || first->hw_frames_ctx == nullptr || second->format != AV_PIX_FMT_CUDA || first->width != second->width || first->height != second->height)
    {
        return false;
    }
    auto const* in = reinterpret_cast<AVHWFramesContext const*>(first->hw_frames_ctx->data);
    auto const* have = cudaFrames_ != nullptr ? reinterpret_cast<AVHWFramesContext const*>(cudaFrames_->data) : nullptr;
    if (have == nullptr || have->sw_format != in->sw_format || have->width != first->width || have->height != first->height * 2 ||
        have->device_ctx != in->device_ctx)
    {
        av_buffer_unref(&cudaFrames_);
        cudaFrames_ = av_hwframe_ctx_alloc(in->device_ref);
        if (cudaFrames_ == nullptr)
        {
            return false;
        }
        auto* ctx = reinterpret_cast<AVHWFramesContext*>(cudaFrames_->data);
        ctx->format = AV_PIX_FMT_CUDA;
        ctx->sw_format = in->sw_format;
        ctx->width = first->width;
        ctx->height = first->height * 2;
        if (av_hwframe_ctx_init(cudaFrames_) < 0)
        {
            av_buffer_unref(&cudaFrames_);
            return false;
        }
    }
    if (av_hwframe_get_buffer(cudaFrames_, out, 0) < 0)
    {
        return false;
    }
    auto const* desc = av_pix_fmt_desc_get(in->sw_format);
    auto const* device = static_cast<AVCUDADeviceContext const*>(in->device_ctx->hwctx);
    if (desc == nullptr || cu->cuCtxPushCurrent(device->cuda_ctx) != CUDA_SUCCESS)
    {
        return false;
    }
    bool const top = pairer_.first() == FieldParity::Top;
    bool ok = true;
    int const planes = av_pix_fmt_count_planes(in->sw_format);
    for (int plane = 0; plane < planes && ok; ++plane)
    {
        for (int i = 0; i < 2 && ok; ++i)
        {
            AVFrame const* field = i == 0 ? first : second;
            bool const isTop = i == 0 ? top : !top;
            CUDA_MEMCPY2D copy = {};
            copy.srcMemoryType = CU_MEMORYTYPE_DEVICE;
            copy.srcDevice = reinterpret_cast<CUdeviceptr>(field->data[plane]);
            copy.srcPitch = static_cast<std::size_t>(field->linesize[plane]);
            copy.dstMemoryType = CU_MEMORYTYPE_DEVICE;
            copy.dstDevice = reinterpret_cast<CUdeviceptr>(out->data[plane]) + (isTop ? 0 : static_cast<CUdeviceptr>(out->linesize[plane]));
            copy.dstPitch = 2 * static_cast<std::size_t>(out->linesize[plane]);
            copy.WidthInBytes = static_cast<std::size_t>(av_image_get_linesize(in->sw_format, first->width, plane));
            copy.Height = static_cast<std::size_t>(planeRows(desc, plane, first->height));
            ok = cu->cuMemcpy2DAsync(&copy, device->stream) == CUDA_SUCCESS;
        }
    }
    ok = ok && cu->cuStreamSynchronize(device->stream) == CUDA_SUCCESS;
    CUcontext popped = nullptr;
    cu->cuCtxPopCurrent(&popped);
    return ok;
#else
    return false;
#endif
}
} // namespace srtgw
