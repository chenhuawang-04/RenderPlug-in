#pragma once

// Render2D::UI -- PngDecodeRuntime: PNG bytes -> RGBA8 pixels (libpng + zlib).
//
// ISOLATION (UI_DESIGN.md §9, §9.1): libpng is included by EXACTLY ONE TU
// (src/Native/PngDecodeRuntime.cpp). This header leaks no libpng types, so it --
// and the public umbrella UI.hpp -- stay backend-free, exactly like the core
// locks FreeType/SDL behind internal targets.
//
// CPU-ONLY, NO INTERNAL ALLOCATION: decoding writes into a CALLER-PROVIDED buffer.
// The runtime owns no dynamic storage, so it pulls neither McVector nor
// MemoryCenter -- the UI lib's lean (fast_math-only) build is preserved. Turning
// the decoded RGBA8 pixels into a sampled GPU texture (filling ImagePng's
// texture_id/generation) is a separate, Vulkan-only step via the core's
// VulkanResourceRuntime buffer->image copy, deferred to the UI-Vulkan stage.

#include <Render2D/Core/Types.hpp>

#include <span>

namespace Render2D::UI {

// Outcome of a decode call.
enum class PngStatus : U32 {
    Ok = 0U,
    InvalidInput,        // empty / null source span
    NotPng,              // not a PNG (bad signature / header)
    InsufficientCapacity,// out_pixels_ smaller than width*height*4
    DecodeError,         // libpng failed mid-decode (corrupt stream)
};

// Source-image facts reported alongside a decode. The decoded OUTPUT is always
// tightly-packed RGBA8 regardless of these; they describe the PNG as authored.
struct PngImageInfo {
    U32 width;
    U32 height;
    U32 has_alpha; // 1 if the source carried an alpha channel / tRNS, else 0
};

// Stateless PNG decoder. Two entry points mirror the natural two-phase flow a
// host uses: size first (to allocate the texture), then decode into that buffer.
struct PngDecodeRuntime {
    // Parse only the PNG header -> dimensions + alpha presence. No full decode.
    static PngStatus readInfo(
        std::span<const U8> png_bytes_,
        PngImageInfo& out_info_) noexcept;

    // Decode to tightly-packed, top-to-bottom RGBA8 (4 bytes/pixel). Palette,
    // grayscale and tRNS are expanded and 16-bit channels are scaled to 8-bit, so
    // the output is always RGBA8. out_pixels_ must hold >= width*height*4 bytes
    // (else InsufficientCapacity, with out_info_ still reporting the dimensions so
    // the caller can resize and retry). out_info_ reports the source facts.
    static PngStatus decodeRgba8(
        std::span<const U8> png_bytes_,
        std::span<U8> out_pixels_,
        PngImageInfo& out_info_) noexcept;

    // Same, with premultiply_alpha_ = true scaling each pixel's RGB by its alpha
    // (round-to-nearest) -- the representation the UI premultiplied-alpha blend
    // pipeline consumes (decision #27; premultiplying at decode/upload is the
    // standard load-time conversion, cheaper than per-frame shader work and
    // filter-friendly). PNG stores straight alpha; the 3-arg overload stays
    // straight for consumers that need the unmultiplied channels.
    static PngStatus decodeRgba8(
        std::span<const U8> png_bytes_,
        std::span<U8> out_pixels_,
        PngImageInfo& out_info_,
        bool premultiply_alpha_) noexcept;
};

} // namespace Render2D::UI
