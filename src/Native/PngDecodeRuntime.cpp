// Render2D::UI -- PngDecodeRuntime implementation.
//
// THE single translation unit that includes libpng (see the header for the
// isolation rationale: no libpng type escapes into any other TU or the umbrella).
//
// Uses libpng 1.6's SIMPLIFIED read API (png_image_*): it expands palette /
// grayscale / tRNS and scales 16-bit channels down to 8-bit internally, so asking
// for PNG_FORMAT_RGBA yields tightly-packed RGBA8 directly -- far less surface
// than the low-level png_struct/png_info path, and no callbacks to get wrong.

#include "Render2D/UI/Native/PngDecodeRuntime.hpp"

#include <png.h>

#include <cstring>

namespace Render2D::UI {

namespace {

// Record the SOURCE image's facts from an already-begun png_image (its `format`
// still reflects the file, before we force an output format).
void fillSourceInfo(const png_image& image_, PngImageInfo& out_info_) noexcept
{
    out_info_.width = static_cast<U32>(image_.width);
    out_info_.height = static_cast<U32>(image_.height);
    out_info_.has_alpha = (image_.format & PNG_FORMAT_FLAG_ALPHA) != 0U ? 1U : 0U;
}

} // namespace

PngStatus PngDecodeRuntime::readInfo(std::span<const U8> png_bytes_, PngImageInfo& out_info_) noexcept
{
    out_info_ = {.width = 0U, .height = 0U, .has_alpha = 0U};
    if (png_bytes_.empty() || png_bytes_.data() == nullptr) {
        return PngStatus::InvalidInput;
    }

    png_image image;
    std::memset(&image, 0, sizeof(image));
    image.version = PNG_IMAGE_VERSION;

    if (png_image_begin_read_from_memory(&image, png_bytes_.data(), png_bytes_.size()) == 0) {
        png_image_free(&image);
        return PngStatus::NotPng;
    }

    fillSourceInfo(image, out_info_);
    png_image_free(&image);
    return PngStatus::Ok;
}

PngStatus PngDecodeRuntime::decodeRgba8(
    std::span<const U8> png_bytes_,
    std::span<U8> out_pixels_,
    PngImageInfo& out_info_) noexcept
{
    return decodeRgba8(png_bytes_, out_pixels_, out_info_, false);
}

PngStatus PngDecodeRuntime::decodeRgba8(
    std::span<const U8> png_bytes_,
    std::span<U8> out_pixels_,
    PngImageInfo& out_info_,
    bool premultiply_alpha_) noexcept
{
    out_info_ = {.width = 0U, .height = 0U, .has_alpha = 0U};
    if (png_bytes_.empty() || png_bytes_.data() == nullptr) {
        return PngStatus::InvalidInput;
    }

    png_image image;
    std::memset(&image, 0, sizeof(image));
    image.version = PNG_IMAGE_VERSION;

    if (png_image_begin_read_from_memory(&image, png_bytes_.data(), png_bytes_.size()) == 0) {
        png_image_free(&image);
        return PngStatus::NotPng;
    }

    // Report the source facts before forcing the output format.
    fillSourceInfo(image, out_info_);

    // Force tightly-packed RGBA8 output (8 bits/channel, alpha present).
    image.format = PNG_FORMAT_RGBA;

    const Usize needed = static_cast<Usize>(PNG_IMAGE_SIZE(image)); // width * height * 4
    if (out_pixels_.data() == nullptr || out_pixels_.size() < needed) {
        png_image_free(&image);
        return PngStatus::InsufficientCapacity;
    }

    // row_stride 0 => default (width*4); no background, no colormap.
    if (png_image_finish_read(&image, nullptr, out_pixels_.data(), 0, nullptr) == 0) {
        png_image_free(&image);
        return PngStatus::DecodeError;
    }

    if (premultiply_alpha_) {
        // PNG is straight alpha; scale RGB by A (round-to-nearest) in place.
        U8* const pixels = out_pixels_.data();
        for (Usize i = 0U; i < needed; i += 4U) {
            const U32 a = pixels[i + 3U];
            pixels[i + 0U] = static_cast<U8>((static_cast<U32>(pixels[i + 0U]) * a + 127U) / 255U);
            pixels[i + 1U] = static_cast<U8>((static_cast<U32>(pixels[i + 1U]) * a + 127U) / 255U);
            pixels[i + 2U] = static_cast<U8>((static_cast<U32>(pixels[i + 2U]) * a + 127U) / 255U);
        }
    }

    png_image_free(&image);
    return PngStatus::Ok;
}

} // namespace Render2D::UI
