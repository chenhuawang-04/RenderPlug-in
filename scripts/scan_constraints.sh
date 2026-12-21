#!/usr/bin/env bash
#
# scan_constraints.sh -- Render2D::UI architecture constraint scanner.
#
# Fails (nonzero exit) if any UI-owned source under include/, src/, or tests/
# violates a non-negotiable invariant inherited from the Render2D core
# (UI_DESIGN.md section 1):
#
#   1. std::vector              -> use Render2D::McVector<T>
#   2. direct Vulkan memory API -> route through VulkanMemoryCenterAllocator
#   3. local math structs       -> use the MMath aliases (Vec2/Mat3/Aabb2)
#
# The vendored third_party/ trees (zlib/libpng) and the build directories are
# NEVER scanned -- the invariants apply only to the UI library's own source.
# Mirrors the core's scripts/scan_constraints.sh (its Stage 17D).
#
# Portable: POSIX grep only (GNU grep features --include and -E). Runs on Linux
# CI runners and on Windows under Git-bash. Invoke as:
#     bash scripts/scan_constraints.sh

set -u

# Resolve the repo root from this script's own location so it runs from any CWD.
script_dir="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)"
repo_root="$(cd "${script_dir}/.." && pwd)"
cd "${repo_root}" || exit 2

# Only UI-owned source roots that exist. third_party/ stays excluded.
roots=()
for candidate_root in include src tests examples; do
    [ -d "${candidate_root}" ] && roots+=("${candidate_root}")
done
if [ "${#roots[@]}" -eq 0 ]; then
    echo "scan_constraints: no source roots found under ${repo_root}" >&2
    exit 2
fi

includes=(--include='*.hpp' --include='*.cpp' --include='*.h' --include='*.inl' --include='*.c')

violations=0

# scan <label> <extended-regex> <fix-hint>
scan() {
    local label="$1"
    local pattern="$2"
    local hint="$3"
    local matches
    # grep exit 0 => a match exists => an invariant was violated.
    matches="$(grep -rnE "${includes[@]}" -e "${pattern}" "${roots[@]}" 2>/dev/null)"
    if [ -n "${matches}" ]; then
        local count
        count="$(printf '%s\n' "${matches}" | wc -l | tr -cd '0-9')"
        echo "FAIL  ${label}  (${count} match(es))"
        echo "      fix: ${hint}"
        printf '%s\n' "${matches}" | sed 's/^/        /'
        violations=$((violations + count))
    else
        echo "ok    ${label}"
    fi
}

echo "Render2D::UI constraint scan over: ${roots[*]}"
echo

scan "no std::vector" \
    'std::vector' \
    'use Render2D::McVector<T>'

# Scoped exemptions for the direct-Vulkan-memory check ONLY. These two gated
# video leaves bring up their OWN devices (video-decode queue / ycbcr feature,
# which the core smoke device and resource runtime cannot model) and document
# that choice in their header comments ("and ONLY here, in this gated leaf").
# Everything else must route through the core VulkanMemoryCenterAllocator.
# Anti-rot: the scan FAILS if an exempt file goes missing, so the list cannot
# silently outlive its justification.
memory_api_exempt=(
    include/Render2D/UI/Native/UiVideoYcbcrSampler.hpp
    include/Render2D/UI/Native/VulkanVideoDecodeRuntime.hpp
)
for exempt in "${memory_api_exempt[@]}"; do
    if [ ! -f "${exempt}" ]; then
        echo "FAIL  stale exemption: ${exempt} no longer exists -- remove it from scripts/scan_constraints.sh"
        violations=$((violations + 1))
    fi
done

memory_roots=()
for root in "${roots[@]}"; do
    # Prune the exempt files from this check's file set (GNU grep has no
    # per-file exclude, so filter the file list instead).
    while IFS= read -r file; do
        memory_roots+=("${file}")
    done < <(find "${root}" -type f \( -name '*.hpp' -o -name '*.cpp' -o -name '*.h' -o -name '*.inl' -o -name '*.c' \) \
             ! -path '*/Native/UiVideoYcbcrSampler.hpp' \
             ! -path '*/Native/VulkanVideoDecodeRuntime.hpp')
done

scan_files() {
    local label="$1"
    local pattern="$2"
    local hint="$3"
    shift 3
    local matches
    matches="$(grep -nE -e "${pattern}" "$@" 2>/dev/null)"
    if [ -n "${matches}" ]; then
        local count
        count="$(printf '%s\n' "${matches}" | wc -l | tr -cd '0-9')"
        echo "FAIL  ${label}  (${count} match(es))"
        echo "      fix: ${hint}"
        printf '%s\n' "${matches}" | sed 's/^/        /'
        violations=$((violations + count))
    else
        echo "ok    ${label}"
    fi
}

if [ "${#memory_roots[@]}" -gt 0 ]; then
    scan_files "no direct Vulkan memory API (exempt: 2 documented video leaves)" \
        'vk(Allocate|Free)Memory|vk(Map|Unmap)Memory|vkBind(Buffer|Image)Memory' \
        'route allocations through the core VulkanMemoryCenterAllocator' \
        "${memory_roots[@]}"
fi

scan "no UI-local math structs" \
    '(struct|class|union)[[:space:]]+(Vec2|Vec3|Vec4|Mat3|Mat4|Aabb2)\b|\bAffine2X3\b' \
    'use Render2D::Vec2/Mat3/Aabb2 (= MMath) with makeAabb2/aabb2Min/aabb2Max'

echo
if [ "${violations}" -gt 0 ]; then
    echo "constraint scan FAILED: ${violations} violation(s)"
    exit 1
fi
echo "constraint scan passed"
exit 0
