#pragma once

// Render2D::UI -- AudioRuntime: the Native PCM side table + playback for AudioClip.
//
// Audio is the second variable-length resource behind a handle (UI_DESIGN.md §2.9,
// §8, §10): an AudioClip component carries only an (asset_id+generation) handle; the
// actual PCM samples live here. Like TextBuffer / PngDecodeRuntime this is CPU-ONLY
// with ZERO INTERNAL ALLOCATION -- the caller supplies the sample arena AND the
// asset table, so the runtime pulls neither McVector nor MemoryCenter and, like
// every Native runtime, is never reached from the umbrella UI.hpp.
//
// Unlike PNG there is no third-party codec to embed: the host hands in
// already-decoded PCM (an audio decode / demux backend -- like MP4 video -- is a
// later batch), exactly as TextBuffer is handed already-valid UTF-8. What this
// runtime OWNS is PLAYBACK: advance() steps clip state per frame (loop / stop), and
// mix() is a deterministic software mixer -- the audio analog of "turn parameters
// into pixels", verifiable by reading the mixed samples back without a device.
//
// FORMAT (first cut, noted for later): interleaved 16-bit signed PCM. mix() only
// sums clips whose bound asset already matches the output (sample_rate,
// channel_count) -- no resampling or channel up/down-mix yet -- and uses saturating
// I16 adds (clamps on overflow; for unclipped material this equals the exact sum).
// Resampling + format conversion are future work, mirroring the SDF runtime's
// documented first-cut simplifications.

#include "Render2D/UI/Component/Media.hpp"

#include <Render2D/Core/Types.hpp>

#include <cmath>
#include <span>

namespace Render2D::UI {

// Outcome of an AudioRuntime call.
enum class AudioRuntimeStatus : U32 {
    Ok = 0U,
    InvalidInput,   // not initialized / bad span / zero format / non-whole frames
    OutOfArena,     // not enough free samples in the caller's arena
    OutOfSlots,     // no free asset slot
    StaleHandle,    // generation mismatch / asset released (and maybe reused)
    NotFound,       // a playing clip's asset id is zero / out of range / stale
    FormatMismatch, // a playing clip's asset format != the requested mix format
};

// A handle to one interned PCM asset. id is (slot index + 1); 0 = null handle.
struct AudioAssetHandle {
    U32 id;
    U32 generation;
};

[[nodiscard]] inline constexpr bool isNullAudioAssetHandle(AudioAssetHandle handle_) noexcept
{
    return handle_.id == 0U;
}

template<class Provider, class Dim>
class AudioRuntime {
public:
    // One PCM asset: a slice of the interleaved-I16 sample arena + its format. POD;
    // the caller owns the backing array.
    struct Asset {
        U32 sample_offset; // offset into the arena, in SAMPLES (not bytes)
        U32 sample_count;  // interleaved sample count (= frame_count * channel_count)
        U32 sample_rate;   // Hz
        U32 channel_count; // 1 = mono, 2 = stereo, ...
        U32 generation;    // bumped on release; matched on resolve
        U32 in_use;        // 1 while live, 0 when free
    };

    AudioRuntime() = default;

    // Bind caller storage. Slots start at generation 1 so any zero-init handle is
    // stale against a fresh slot.
    void initialize(std::span<I16> sample_arena_, std::span<Asset> assets_) noexcept
    {
        sample_arena = sample_arena_;
        assets = assets_;
        used_samples = 0U;
        live_count = 0U;
        for (Asset& asset : assets) {
            asset = {.sample_offset = 0U, .sample_count = 0U, .sample_rate = 0U,
                     .channel_count = 0U, .generation = 1U, .in_use = 0U};
        }
        initialized = true;
    }

    // Copy interleaved PCM into the arena and allocate an asset slot. pcm_ must be a
    // whole number of frames (size a multiple of channel_count_).
    AudioRuntimeStatus intern(
        std::span<const I16> pcm_,
        U32 sample_rate_,
        U32 channel_count_,
        AudioAssetHandle& out_handle_) noexcept
    {
        out_handle_ = {.id = 0U, .generation = 0U};
        if (!initialized || sample_rate_ == 0U || channel_count_ == 0U) {
            return AudioRuntimeStatus::InvalidInput;
        }
        const Usize size = pcm_.size();
        if ((pcm_.data() == nullptr && size != 0U) || size > kMaxAssetSamples ||
            (size % channel_count_) != 0U) {
            return AudioRuntimeStatus::InvalidInput;
        }
        if (size > sample_arena.size() - used_samples) { // used_samples <= arena size
            return AudioRuntimeStatus::OutOfArena;
        }
        U32 slot_index = 0U;
        if (!allocateSlot(slot_index)) {
            return AudioRuntimeStatus::OutOfSlots;
        }

        const U32 offset = used_samples;
        for (Usize i = 0U; i < size; ++i) {
            sample_arena[offset + i] = pcm_[i];
        }
        used_samples = offset + static_cast<U32>(size);

        Asset& asset = assets[slot_index];
        asset.sample_offset = offset;
        asset.sample_count = static_cast<U32>(size);
        asset.sample_rate = sample_rate_;
        asset.channel_count = channel_count_;
        asset.in_use = 1U;
        ++live_count;

        out_handle_ = {.id = slot_index + 1U, .generation = asset.generation};
        return AudioRuntimeStatus::Ok;
    }

    // Generation-checked view of an asset's samples + its format.
    AudioRuntimeStatus resolve(
        AudioAssetHandle handle_,
        std::span<const I16>& out_samples_,
        Asset& out_asset_) const noexcept
    {
        const Asset* asset = nullptr;
        const AudioRuntimeStatus status = lookup(handle_, asset);
        if (status != AudioRuntimeStatus::Ok) {
            return status;
        }
        out_samples_ = std::span<const I16>(sample_arena.data() + asset->sample_offset, asset->sample_count);
        out_asset_ = *asset;
        return AudioRuntimeStatus::Ok;
    }

    // Stamp an asset onto an AudioClip: asset_id/generation + duration_s (frames /
    // sample_rate), reset to a stopped clip at full volume / no loop. flags preserved.
    AudioRuntimeStatus fillClip(AudioAssetHandle handle_, AudioClip<Provider, Dim>& out_) const noexcept
    {
        const Asset* asset = nullptr;
        const AudioRuntimeStatus status = lookup(handle_, asset);
        if (status != AudioRuntimeStatus::Ok) {
            return status;
        }
        out_.asset_id = handle_.id;
        out_.asset_generation = handle_.generation;
        out_.volume = 1.0F;
        out_.playback_pos_s = 0.0F;
        out_.duration_s = assetDurationSeconds(*asset);
        out_.play_state = kAudioStopped;
        out_.loop_flag = 0U;
        return AudioRuntimeStatus::Ok;
    }

    // Invalidate a handle: bump the slot's generation and free it. Samples are not
    // reclaimed (bump arena).
    AudioRuntimeStatus release(AudioAssetHandle handle_) noexcept
    {
        const Asset* probe = nullptr;
        const AudioRuntimeStatus status = lookup(handle_, probe);
        if (status != AudioRuntimeStatus::Ok) {
            return status;
        }
        Asset& asset = assets[handle_.id - 1U];
        ++asset.generation;
        asset.in_use = 0U;
        asset.sample_count = 0U;
        --live_count;
        return AudioRuntimeStatus::Ok;
    }

    // Drop all assets and reclaim the whole arena; bump every live slot's generation
    // so outstanding handles go stale. Storage stays bound.
    void reset() noexcept
    {
        for (Asset& asset : assets) {
            if (asset.in_use != 0U) {
                ++asset.generation;
            }
            asset.in_use = 0U;
            asset.sample_count = 0U;
        }
        used_samples = 0U;
        live_count = 0U;
    }

    // Advance every kAudioPlaying clip's playback_pos_s by dt_s_. A clip reaching its
    // duration either wraps (loop_flag) or parks at the end and stops. Pure state
    // machine -- touches no asset table, hence static. dt_s_ must be >= 0.
    static AudioRuntimeStatus advance(std::span<AudioClip<Provider, Dim>> clips_, float dt_s_) noexcept
    {
        if (!(dt_s_ >= 0.0F)) { // also rejects NaN
            return AudioRuntimeStatus::InvalidInput;
        }
        for (AudioClip<Provider, Dim>& clip : clips_) {
            if (clip.play_state != kAudioPlaying) {
                continue;
            }
            float pos = clip.playback_pos_s + dt_s_;
            if (clip.duration_s > 0.0F && pos >= clip.duration_s) {
                if (clip.loop_flag != 0U) {
                    pos = std::fmod(pos, clip.duration_s);
                } else {
                    pos = clip.duration_s;
                    clip.play_state = kAudioStopped;
                }
            }
            clip.playback_pos_s = pos;
        }
        return AudioRuntimeStatus::Ok;
    }

    // Software-mix every kAudioPlaying clip whose bound asset matches (sample_rate_,
    // channel_count_) into out_frames_ (interleaved I16, out_frame_count_ frames).
    // Each clip is sampled from its playback_pos_s, scaled by its volume, summed with
    // saturating I16 adds. Clips bound to a different format are skipped and reported
    // via FormatMismatch; clips whose asset is missing/stale via NotFound -- the mix
    // still completes for the rest.
    AudioRuntimeStatus mix(
        std::span<const AudioClip<Provider, Dim>> clips_,
        U32 sample_rate_,
        U32 channel_count_,
        std::span<I16> out_frames_,
        U32 out_frame_count_) const noexcept
    {
        if (!initialized || sample_rate_ == 0U || channel_count_ == 0U) {
            return AudioRuntimeStatus::InvalidInput;
        }
        const U64 out_samples = static_cast<U64>(out_frame_count_) * static_cast<U64>(channel_count_);
        if (out_samples > out_frames_.size()) {
            return AudioRuntimeStatus::InvalidInput;
        }
        const auto out_n = static_cast<U32>(out_samples);

        I16* const out = out_frames_.data();
        for (U32 i = 0U; i < out_n; ++i) {
            out[i] = 0;
        }

        bool had_mismatch = false;
        bool had_missing = false;
        for (const AudioClip<Provider, Dim>& clip : clips_) {
            if (clip.play_state != kAudioPlaying) {
                continue;
            }
            std::span<const I16> samples{};
            Asset asset{};
            const AudioRuntimeStatus status =
                resolve({.id = clip.asset_id, .generation = clip.asset_generation}, samples, asset);
            if (status != AudioRuntimeStatus::Ok) {
                had_missing = true;
                continue;
            }
            if (asset.sample_rate != sample_rate_ || asset.channel_count != channel_count_) {
                had_mismatch = true;
                continue;
            }
            mixOneClip(clip, samples, channel_count_, sample_rate_, out, out_n);
        }

        if (had_mismatch) {
            return AudioRuntimeStatus::FormatMismatch;
        }
        if (had_missing) {
            return AudioRuntimeStatus::NotFound;
        }
        return AudioRuntimeStatus::Ok;
    }

    [[nodiscard]] U32 usedSamples() const noexcept { return used_samples; }
    [[nodiscard]] U32 capacitySamples() const noexcept { return static_cast<U32>(sample_arena.size()); }
    [[nodiscard]] U32 liveCount() const noexcept { return live_count; }
    [[nodiscard]] bool isInitialized() const noexcept { return initialized; }

private:
    static constexpr Usize kMaxAssetSamples = 0xFFFFFFFFULL;

    static float assetDurationSeconds(const Asset& asset_) noexcept
    {
        if (asset_.channel_count == 0U || asset_.sample_rate == 0U) {
            return 0.0F;
        }
        const U32 frames = asset_.sample_count / asset_.channel_count;
        return static_cast<float>(frames) / static_cast<float>(asset_.sample_rate);
    }

    static I16 clampToI16(I32 value_) noexcept
    {
        constexpr I32 kMax = 32767;
        constexpr I32 kMin = -32768;
        if (value_ > kMax) {
            return static_cast<I16>(kMax);
        }
        if (value_ < kMin) {
            return static_cast<I16>(kMin);
        }
        return static_cast<I16>(value_);
    }

    // Add one clip's contribution into the output, starting from its playhead frame.
    // Past the asset end: wrap if looping, else contribute silence for the rest.
    static void mixOneClip(
        const AudioClip<Provider, Dim>& clip_,
        std::span<const I16> samples_,
        U32 channel_count_,
        U32 sample_rate_,
        I16* out_,
        U32 out_n_) noexcept
    {
        const U32 count = static_cast<U32>(samples_.size());
        if (count == 0U) {
            return;
        }
        const float pos = clip_.playback_pos_s > 0.0F ? clip_.playback_pos_s : 0.0F;
        const auto frame = static_cast<U32>(std::lround(static_cast<double>(pos) * static_cast<double>(sample_rate_)));
        const U64 base = static_cast<U64>(frame) * static_cast<U64>(channel_count_);
        const bool loop = clip_.loop_flag != 0U;

        for (U32 i = 0U; i < out_n_; ++i) {
            U64 src = base + i;
            if (src >= count) {
                if (!loop) {
                    continue;
                }
                src %= count; // count is a whole number of frames, so stays channel-aligned
            }
            const auto scaled = static_cast<I32>(
                std::lround(static_cast<double>(samples_[static_cast<Usize>(src)]) * static_cast<double>(clip_.volume)));
            out_[i] = clampToI16(static_cast<I32>(out_[i]) + scaled);
        }
    }

    // Validate a handle (range + generation + in_use) and yield its live asset.
    AudioRuntimeStatus lookup(AudioAssetHandle handle_, const Asset*& out_asset_) const noexcept
    {
        out_asset_ = nullptr;
        if (!initialized) {
            return AudioRuntimeStatus::InvalidInput;
        }
        if (handle_.id == 0U || handle_.id > assets.size()) {
            return AudioRuntimeStatus::NotFound;
        }
        const Asset& asset = assets[handle_.id - 1U];
        if (asset.in_use == 0U || asset.generation != handle_.generation) {
            return AudioRuntimeStatus::StaleHandle;
        }
        out_asset_ = &asset;
        return AudioRuntimeStatus::Ok;
    }

    // First free slot (reuses released slots; their generation is already bumped).
    bool allocateSlot(U32& out_index_) noexcept
    {
        for (Usize i = 0U; i < assets.size(); ++i) {
            if (assets[i].in_use == 0U) {
                out_index_ = static_cast<U32>(i);
                return true;
            }
        }
        return false;
    }

    std::span<I16> sample_arena{};
    std::span<Asset> assets{};
    U32 used_samples = 0U;
    U32 live_count = 0U;
    bool initialized = false;
};

} // namespace Render2D::UI
