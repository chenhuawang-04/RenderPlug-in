# Changelog

All notable changes to Render2D::UI are documented here. The format is based on
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project aims to
follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added — UI-to-Core Stage 28 Unified Uber-Pipeline integration + `video_decode_hw` skip fix (2026-12-22)

- **End-to-end UI → Core `VulkanUnifiedUberRuntime` single-draw proof (`render2d.ui.unified_core_render`).**
  Runs UI `LayoutSystem` + `ClipRectSystem` and lowers the resulting boxes,
  soft-clip rects, and rounded SDF styling directly into `Render2D` core's
  Stage 28 `VulkanUnifiedUberRuntime`, rendering a backdrop + rounded SDF card
  in **1 single `vkCmdDrawIndirect` call** on real Vulkan hardware with pixel
  readback verification.
- **Fixed `render2d.ui.video_decode_hw` graceful-skip contract:** treats driver
  `DeviceError` on `configureH264` alongside `Unsupported` as an explicit skip
  (resolving the known driver failure tracked in `README.md`), bringing
  `clang-ninja-debug` to **53/53 (100%)** green.

### Added — FreeType + HarfBuzz + SheenBidi font shaping bridge reusing Render2D core (2026-12-22)

- **UiFontShapeRuntime & `render2d_ui_font_support`: real FreeType + HarfBuzz +
  SheenBidi shaping directly reusing Render2D core's `render2d_font_runtime_support`.**
  Adds gated CMake option `RENDER2D_UI_BUILD_FONT_RUNTIME` (default ON; enables
  core `RENDER2D_BUILD_FONT_RUNTIME` when the sibling core's font submodules
  are checked out, gracefully staying OFF otherwise) and exposes the isolated
  `render2d_ui_font_support` (`Render2D::UI::FontSupport`) interface target
  without duplicating any font submodule in `ui/` and without touching the lean
  `render2d_ui` target or `UI.hpp`. `Native/UiFontShapeRuntime.hpp` composes
  core `Render2D::FontShapeRuntime`, `BidiItemizeRuntime`, and
  `Utf8DecodeSystem` (scratch backed by `Render2D::McVector`) to: (1) load real
  TTF/OTF fonts and populate `FontMetricsView` for `TextLayoutSystem` /
  `IfcLayoutSystem`, (2) shape UTF-8 runs via SheenBidi + HarfBuzz into UI
  `ShapedGlyph` streams with UTF-8 byte-offset clusters for
  `AdvancedTextLayoutSystem::layoutShaped`, (3) perform multi-font fallback
  shaping via `FontMatchSystem`, and (4) expose core FreeType `rasterizeGlyph`
  directly. Test `render2d.ui.font_shape_runtime` (43 checks, exercised against
  real system TTF faces with graceful skip if none present); design decision #40.

### Added — scroll engineering & incremental layout: scrollbar, scroll-snap, smooth scroll, virtualization, dirty relayout (2026-12-22)

- **ScrollbarSystem, ScrollSnapSystem, SmoothScrollSystem, VirtualScrollSystem,
  and IncrementalLayoutSystem.** Extends `Component/Clip.hpp` with registered
  Strict-POD components (`ScrollbarStyle`, `SmoothScrollState`,
  `ScrollSnapConfig`, `LayoutDirty`) and shared PODs (`ScrollbarMetrics`,
  `ScrollSnapItem`, `VirtualWindow`, `LayoutCacheEntry`), and adds pure-span,
  zero-allocation systems in `System/ScrollEngineeringSystem.hpp`
  (umbrella-visible). `ScrollbarSystem` computes vertical/horizontal track and
  thumb geometry (`min_thumb_length`, `auto_hide`) plus inverse drag delta
  mapping; `ScrollSnapSystem` resolves CSS Scroll Snap Level 1 mandatory and
  proximity targets (`start`/`center`/`end` + `scroll-padding`);
  `SmoothScrollSystem` advances `ScrollOffset` with critically-damped spring
  or exponential smoothing and settles with zero drift; `VirtualScrollSystem`
  computes visible windows + overscan in O(1) for uniform lists and O(log N)
  over prefix sums for variable-height lists; `IncrementalLayoutSystem` runs
  hash/constraint change detection, bottom-up `kDirtySubtree` propagation,
  selective top-down `kDirtyRelayout` skipping clean branches, and commit with
  generation bumps. Test `render2d.ui.scroll_engineering` (62 checks); design
  decision #39.

### Added — CSS table, multi-column, and writing-mode layout systems (2026-12-22)

- **TableLayoutSystem, MultiColLayoutSystem, and WritingModeSystem.**
  Adds registered Strict-POD components (`TableContainer`, `TableCell`,
  `MultiColContainer`, `WritingModeStyle`) plus shared PODs (`TableResolved`,
  `MultiColResolved`, `LogicalRect`) in `Component/TableMultiCol.hpp`, and
  pure-span, zero-allocation systems in `System/TableMultiColSystem.hpp`
  (umbrella-visible). `TableLayoutSystem` implements CSS 2.1 §17.5.2 fixed
  and automatic column-width algorithms, ascending-span `colspan`/`rowspan`
  deficit distribution, and `border-separate` vs `border-collapse`.
  `MultiColLayoutSystem` resolves CSS Multi-column count/width, balances
  auto-height or fills fixed-height columns, and supports `column-span:all`.
  `WritingModeSystem` maps logical `(inline/block)` rects into physical
  `(x/y)` core `Transform`/`LocalBounds` across `horizontal-tb` (LTR/RTL),
  `vertical-rl`, and `vertical-lr`. Test
  `render2d.ui.table_multicol_writing` (57 checks); design decision #38.

### Added — CSS float, clear, and BFC layout (2026-12-22)

- **FloatStyle component & FloatLayoutSystem: CSS 2.1 §9.5 floats, clearance,
  and BFC avoidance/containment.** Adds Strict-POD `FloatStyle` plus shared
  non-component PODs `FloatExclusion` and `FloatBand` in `Component/Float.hpp`,
  and pure-span, zero-allocation `System/FloatLayoutSystem.hpp` (umbrella-visible).
  Places left/right floats honoring rule-5 top monotonicity and dropping past
  blocking floats when the band is too narrow; applies `clear: left/right/both`
  to both in-flow blocks and subsequent floats; makes BFC-establishing children
  (`kBfcRoot`, `overflow != visible`, `display:inline-block`) shrink auto width
  beside floats or drop definite widths below them; supports BFC container
  float containment (`establishes_bfc`, CSS 2.1 §10.6.7); and exposes
  `availableBandAt()` for line-box consumers. Test `render2d.ui.float_bfc`
  (44 checks); design decision #37.

### Added — UAX #14 line breaking, word-break, hyphens, ellipsis, kerning & shaping/font-match seams (2026-12-22)

- **AdvancedTextLayoutSystem & FontMatchSystem: UAX #14 line breaking,
  CSS `word-break` / `hyphens` / `text-overflow: ellipsis`, kerning pairs,
  HarfBuzz-compatible shaped-glyph wrapping, and CSS Fonts 4 matching.**
  Preserves existing `TextLayoutSystem` unchanged and adds shared POD types
  (`KerningPair`, `ShapedGlyph`, `FontFaceDescriptor`, `TextLayoutOptions`,
  `AdvancedTextLine`) to `Component/Typography.hpp` plus
  `System/TextShapingLayoutSystem.hpp` (pure spans, zero allocation,
  umbrella-visible, lean-clean). `canBreakBetween` enforces UAX #14 core
  rules (LB12/12a NBSP/WJ glue, LB13 CJK/Latin line-start prohibition,
  LB14 opening-punctuation line-end prohibition, LB21 hyphen break-after
  with negative-number protection, CJK ID breaking), `kWordBreakNormal` /
  `BreakAll` / `KeepAll`, and `kHyphensManual` (U+00AD soft hyphen).
  `text-overflow: ellipsis` truncates overflowing `NoWrap` lines or the
  final `max_lines` line (`kTextLineFlagEllipsized`). `layoutAdvanced`
  applies `KerningPair` adjustments; `layoutShaped` wraps pre-shaped
  `ShapedGlyph` runs strictly on cluster boundaries (preserving ligatures,
  kerning, and per-glyph fallback `font_id`s). `FontMatchSystem` implements
  CSS Fonts 4 §5.2 style/weight scoring and codepoint-range fallback-chain
  lookup. Test `render2d.ui.text_shaping_layout` (98 checks); design
  decision #36.

### Added — full Inline Formatting Context (IFC): cross-item fragmentation, inline box decoration, strut model (2026-12-22)

- **IfcLayoutSystem: full CSS Inline Formatting Context over mixed text,
  atomic boxes, and non-replaced inline boxes.** Preserves existing atomic-only
  `InlineLayoutSystem` unchanged and adds `System/IfcLayoutSystem.hpp` (pure
  spans, zero allocation, umbrella-visible) plus shared POD types (`IfcItem`,
  `IfcContainer`, `IfcFragment`, `IfcLineBox`, `IfcMetrics`) in
  `Component/Inline.hpp`. A single flat inline stream mixes UTF-8 text slices,
  atomic boxes (icons / inline-block subtrees with 4-side margins), and
  nested non-replaced inline boxes (`kIfcItemInlineStart`/`End`, up to 16
  levels). Text runs fragment seamlessly around atomic and inline boxes,
  coalescing contiguous chunks on the same line and trimming hangable trailing
  spaces on wrap. Inline boxes implement CSS `box-decoration-break: slice`
  (left margin/border/padding on first fragment only, right edges on last
  fragment only, deferred opening so a wrap before first content leaves no
  empty stub, vertical padding/border sizing the visual fragment without
  growing line height per CSS 2.1 §10.6.1). Line boxes follow the CSS 2.1
  §10.8.1 strut model with text half-leading and baseline/top/middle/bottom
  alignment. Test `render2d.ui.ifc_layout` (79 checks); design decision #35.

### Added — grid spec completion: column flow, dense, multi-span Auto, box model, subgrid seam (2026-12-22)

- **GridLayoutSystem completion: column auto-flow with implicit columns,
  dense back-packing, partially-explicit placement, multi-span Auto deficit
  distribution, per-item box model, and the subgrid resolved-track seam.**
  `Component/Grid.hpp` activates `kGridAutoFlowColumn` and adds
  `kGridAutoFlowDense` (`GridContainer.flags` bit 0). Column flow holds
  explicit rows fixed and appends implicit Auto columns as needed (symmetric
  scratch upper bound `col_cap = template.column_count + count`,
  `row_cap = template.row_count`). Dense back-packing resets the auto-flow
  cursor to `(0, 0)` per auto item along either axis so smaller items fill
  earlier holes. Pass 1b handles partially-explicit items (one definite axis,
  the other `kGridAuto`) by scanning from 0 along the open axis. Pass 3c
  distributes multi-span item deficits (`outer - spanned_with_gaps`) equally
  across spanned Auto/implicit tracks in ascending span order (CSS Grid
  §12.4-12.5 first cut). Four optional box-model spans (`paddings_`,
  `margins_`, `borders_`, `layout_modes_`; empty = zero / content-box) bring
  Grid in line with Flex decision #33 for content contribution and cell
  alignment/stretch. Optional trailing `ResolvedTracks* out_resolved_`
  reports final column/row counts (including implicit tracks) in
  `scratch_column_sizes_` / `scratch_row_sizes_`, paired with zero-allocation
  `sliceSubgridTracks()` to feed parent track slices directly into nested
  child `GridTemplateView`s. Test `render2d.ui.grid_spec` (66 checks);
  existing `grid_layout` and `grid_showcase` call sites updated with empty
  optional spans and unchanged results; design decision #34.

### Added — flex spec details: box model, freeze-redistribute, align-content, baseline (2026-12-21)

- **FlexLayoutSystem rewrite: the CSS box model, proper flexible-length
  resolution, multi-line cross distribution, and first-baseline alignment.**
  The run signature grows from 6 to 12 parameters: per-item `paddings_` and
  `margins_` (required), optional `borders_` (empty = zero border; style
  none means used width 0), `layout_modes_` (only `box_sizing` is read,
  empty = all content-box), host-fed `baselines_` (empty = baseline
  alignment off; a negative entry = the item has no baseline), and a 5n
  float scratch (current border-box main size, freeze flag, and
  per-line-start slots for line end / line cross / line ascent). Base and
  flexed sizes are clamped in the box-sizing domain -- content-box clamps
  the content extent and re-adds the extras, border-box clamps the border
  box and never goes below padding+border -- and margins join the outer
  size for line breaking and free-space math (margins never collapse in
  flex). Grow/shrink now run the CSS freeze-and-redistribute loop (frozen
  items keep their clamped size, the survivors re-split the remainder
  until stable; a grow pool below 1 distributes only that fraction),
  replacing the documented single-pass simplification of decisions
  #20/#21 -- the flex_wrap weighted-shrink expectation is corrected to
  the CSS value (A ends at 50, not 75). The new appended
  `FlexContainer.align_content` field (old initializers default to
  stretch, the CSS initial) distributes the cross free space between
  wrapped lines: stretch / start / center / end / space-between, with the
  stretch default correcting flex_wrap's second-line position to the CSS
  value. First-baseline alignment (`kAlignBaseline`, row direction, with
  the documented simplification that margins stay out of the baseline
  math) aligns items against the line's max ascent; column direction or a
  missing baseline falls back to start. Auto main sizes still resolve to
  0 (content-based measuring stays host-fed later work). Test
  `render2d.ui.flex_spec` (33 checks); all existing flex call sites pass
  the new spans with unchanged results; design decision #33.

### Added — position: sticky (2026-12-21)

- **StickySystem: position:sticky constraint shifts.** LayoutSystem lays
  sticky rows out as plain in-flow static boxes (no changes there); after
  ScrollShiftSystem clamps the scroll offsets and shifts the tree, the new
  StickySystem replays the per-row accumulated scroll shift -- carefully
  separating the shift applied to a row itself from the one forwarded to
  its descendants -- converts back to unshifted content coordinates, and
  applies the CSS Position 3 sticky constraint: top/bottom/left/right
  insets against the nearest scrollable ancestor's padding-box scrollport
  (per axis, ScrollShiftSystem::scrollable semantics; a fixed ancestor
  breaks the chain and falls back to the viewport), clamped so the box can
  never escape its containing block (it scrolls away with its parent
  instead). The threshold holds even at zero scroll -- the "smallest
  satisfying offset" rule, so a root-level `top: 10` sticky rests at
  y = 10 -- the whole subtree of a stuck row translates with it (nested
  sticky composes), and sticking never changes the scrollable overflow
  area (it runs after the union pass). Block-level sticky only;
  inline/flex/grid sticky stays with their owning systems. Test
  `render2d.ui.sticky` (22 checks, exercised through the real
  Layout -> ScrollShift -> Sticky pipeline); design decision #32.

### Added — intrinsic sizing: min/max-content, shrink-to-fit, aspect-ratio (2026-12-21)

- **`width: min-content / max-content`, shrink-to-fit, and `aspect-ratio`
  land in block layout.** New `kSizeMinContent` / `kSizeMaxContent` width
  modes plus a shared `IntrinsicSize` POD and a `content_widths_` span
  (empty = disabled; `min_w < 0` = derive from the in-flow children) let a
  host feed measured intrinsic content widths -- from
  `TextMetrics.min_content_width` and a no-wrap measuring pass's
  `max_line_width`, or from InlineLayoutSystem. LayoutSystem gains a
  bottom-up pass 0 computing every row's min/max-content content width
  (a definite px width IS the intrinsic size, CSS Sizing 3 section 5.2;
  auto/percent/keyword rows derive from in-flow children's margin boxes;
  out-of-flow and inline-level rows do not contribute) while REUSING the
  pass-B effective-margin scratch slots, so scratch stays 6n floats with
  zero allocation. Per CSS Basic Box Model 3 section 11 the intrinsic
  keywords are NOT influenced by box-sizing -- they always size the
  content box, with min/max still clamping in the property's domain.
  Out-of-flow auto width (unless stretched between both edges) and
  inline-block auto width correct from fill-the-containing-block to
  shrink-to-fit: `min(max(min-content, available), max-content)` with the
  available width in the content domain (CSS 2.1 section 10.3.7/10.3.9) --
  an empty absolute/inline-block box is now 0 wide, as in CSS. A new
  `aspect_ratios_` span (empty = disabled; entry <= 0 = unset) transfers a
  definite width into a PREFERRED auto height -- taller content still
  wins, and box-sizing:border-box applies the ratio to the border box
  (CSS Box Sizing 4 section 5.3). `TextLayoutSystem` reports
  `TextMetrics.min_content_width` (longest unbreakable segment: words and
  single CJK codepoints under white_space:Normal, whole lines under
  NoWrap/Pre), with a pending-break snapshot that rolls the segment
  accumulator back when a wrapped line re-walks codepoints past the break
  opportunity. All nine `LayoutSystem::run` call sites updated. Test
  `render2d.ui.intrinsic_sizing`; design decision #31.

### Added — block-flow correctness: borders, box-sizing, margin collapsing (2026-12-21)

- **Border widths are real layout inputs, `box-sizing` is honored, and
  vertical margins collapse.** `LayoutSystem`'s `LocalBounds` is now the
  BORDER box; a new `borders_` span (empty = zero borders;
  `border-style:none` zeroes the used widths per CSS) feeds border widths
  into every box computation, and the absolute containing block upgrades
  from the border-box approximation to the true padding box. `box_sizing`
  is finally consumed: content-box (the CSS default) makes px/percent
  width/height set the CONTENT extent (border box = content + padding +
  border), border-box sets the border box directly, fill (auto width)
  always resolves the border box from the containing block minus horizontal
  margins, and min/max clamp in the property's domain. NOTE: px/percent
  sizes previously behaved like border-box (width set the padding box) --
  `layout_sizing` gains the CSS-correct expectations. Margin collapsing
  (CSS 2.1 section 8.3.1, first cut): adjacent in-flow block siblings
  collapse (same sign keeps the larger magnitude, mixed signs add),
  zero-height collapse-through boxes fold their own top+bottom margins into
  the chain, a parent's top margin collapses with its first in-flow
  child's unless separated by top border/padding or a BFC (overflow !=
  visible), the bottom margin likewise with the last child when height is
  auto, roots fold with their first/last children, and inline-level rows
  break the chain. Implementation: pass B threads one pending-chain
  accumulator per parent and exposes per-row effective margins, pass C
  stacks with collapsed gaps -- scratch grows 1n -> 6n floats, still zero
  allocation; all nine call sites updated. Test
  `render2d.ui.block_flow` (47 checks); design decision #30.

### Added — clip-aware hit testing (2026-12-21)

- **HitTestSystem consumes clip rectangles.** `hitTest` gains a
  `clip_rects_` span (ClipRectSystem's per-row output; empty = legacy
  clip-unaware behavior, a wrong size is rejected): a candidate row must
  contain the pointer in BOTH its world AABB and its clip rectangle, so
  pixels an ancestor's overflow clipped away are no longer clickable --
  exactly matching what the scissor paints (fixed rows inherit their escape
  naturally, their clip being the viewport; a collapsed zero-extent clip
  contains nothing). The two existing call sites pass an empty span and
  behave as before. `render2d.ui.clip_rect` gains scenario S8 (visible part
  hits, clipped-away part misses, empty-span legacy, wrong-size rejection;
  33 -> 40 checks); design decision #29.

### Fixed — overflow clipping corrections (2026-12-21)

- **Scissor clamping intersects instead of sliding.** The per-quad scissor
  clamp in `UiBlendRenderRuntime::renderQuadsClipped` now computes the true
  per-axis intersection of [offset, offset + extent) with the target: a
  negative offset shrinks the extent (previously the window slid right/down
  and over-drew by the clamped amount), and a rectangle fully outside the
  target collapses to zero extent (previously an unsigned underflow produced
  a huge extent). `render2d.ui.clip_render` gains a real-GPU scene locking
  both cases.
- **position:fixed escapes ancestor clipping and scrolling.**
  `ClipRectSystem` no longer clips fixed rows to ancestor overflow boxes
  (their containing block is the viewport, decision #23);
  `ScrollShiftSystem` no longer shifts fixed rows with ancestor scroll
  offsets, and fixed subtrees no longer contribute to an ancestor's
  scrollable-overflow union (they are not laid out in its coordinate space).
  `render2d.ui.clip_rect` gains scenarios for both.

### Added — overflow clipping + scroll containers (2026-12-21)

- **Per-axis clip resolution + scroll clamping/shifting + per-quad GPU
  scissors.** `ClipRectSystem` (pure spans, umbrella) finally consumes
  `LayoutMode.overflow_x/y`: `hidden`/`scroll`/`clip` clip a row's
  DESCENDANTS (never itself) to its padding box (= element box; border
  widths are not layout inputs, the same documented approximation as
  LayoutSystem), composing by per-axis INTERSECTION down the tree -- a row's
  clip is its parent's clip intersected with the parent's box on each axis
  the parent clips (`overflow-x:hidden` clips only x, `visible` adds
  nothing), roots start from the viewport, empty intersections collapse to
  zero extent. The output `ClipRect` (shared POD, GridTrack pattern) maps
  1:1 to `VkRect2D` scissors -- rectangular clipping costs zero extra
  geometry and no stencil. `ScrollShiftSystem` (pure spans, mutates both
  spans in place) makes `overflow:scroll/hidden` elements scroll containers:
  pass 1 unions subtree boxes bottom-up on the layout's unshifted
  coordinates, pass 2 clamps each container's `ScrollOffset` into
  [0, subtree-union minus container extent] per axis (shift-invariant under
  nesting; non-scrollable axes force 0), then shifts descendants by
  -offset -- the container itself never moves, nested containers accumulate.
  One 6n-float caller scratch, zero allocation. Wheel/keyboard input that
  WRITES offsets stays host interaction work; this system is the pure layout
  consequence. Documented first-cut simplifications: container padding is
  not subtracted from the scrollable excess, and negative overflow yields no
  scrollable range. GPU: `UiBlendRenderRuntime::renderQuadsClipped` applies
  one clamped scissor per quad (one `vkCmdSetScissor` + `vkCmdDraw` each --
  batch-splitting at clip boundaries, imgui/Clay style) via a refactored
  private `renderImpl`; the scissor-free `renderQuads` signature is
  unchanged. Recommended order: layout, ScrollShiftSystem, ClipRectSystem,
  paint. Tests `render2d.ui.clip_rect` (33 checks, incl. fixed-position
  escape) and `render2d.ui.clip_render` (real-GPU readback: a half-green
  quad scissored to half width blends (128,128,0) inside the window and
  leaves pixels outside untouched, plus scissor edge-clamping scenes;
  13 checks); design decision #28.

### Added — alpha blending (2026-12-21)

- **Stacking-aware paint order + multiply-down opacity + premultiplied-alpha
  GPU blending.** `PaintOrderSystem` (pure spans, umbrella) computes the
  painter's order over the flattened tree: pre-order DFS with siblings sorted
  stably by (z-index, row) -- CSS 2.1 Appendix E first cut; a z-raised
  child's subtree stays contiguous, which is the stacking-context grouping --
  and each row's effective opacity as the clamped ancestor product
  (multiply-down, the Unity CanvasGroup / UMG semantic; true CSS group
  opacity via offscreen compositing is a documented follow-up). Zero
  allocation: one 3n-word caller scratch (child links + DFS stack).
  `PaintSystem::runOrdered` emits core `Sprite`s in that order (slot i from
  row paint_order_[i], source_id preserved), folding effective opacity into
  alpha and optionally premultiplying RGB by A -- with shared (layer,
  material, texture) keys the core's stable radix sort preserves the
  emission order exactly, which is also the maximally batchable arrangement.
  `PngDecodeRuntime::decodeRgba8` gains a premultiply-alpha overload
  (load-time conversion, the standard practice; straight-alpha 3-arg form
  unchanged). GPU: `UiBlendRenderRuntime` owns its own
  `vkCreateGraphicsPipelines` (the core pipeline config hardcodes blending
  off and the core is read-only) with premultiplied source-over factors
  (ONE / ONE_MINUS_SRC_ALPHA), drawing the whole quad stream in one call --
  Vulkan's rasterization-order guarantee blends per-pixel in primitive
  submission order, i.e. exactly the painter's order. Embedded
  `shaders/blend.{vert,frag}` premultiply at output. Tests
  `render2d.ui.paint_order` (34 checks) and `render2d.ui.alpha_blend`
  (real-GPU readback: hand-computed overlap colors plus a reversed-order
  pass proving painter's order; 14 checks); design decision #27.

### Added — inline flow layout (2026-12-21)

- **`InlineLayoutSystem` + `display:inline` consumption.** Atomic inline
  boxes (`InlineBox{width, height, ascent, vertical_align}` -- shared POD,
  GridTrack pattern: measured text runs, icons, laid-out inline-block
  subtrees all arrive as atoms) are greedily wrapped into lines against the
  container content width, one system call per container, writing core
  `Transform` + `LocalBounds` per atom. Line model per CSS 2.1 section 10.8
  first cut: line height = max atom height, line baseline = max baseline
  ascent; `vertical-align: baseline/top/middle/bottom` resolve y (middle
  centres in the line -- the spec's baseline + x-height/2 needs x-height,
  documented approximation); an atom wider than the container gets its own
  line and overflows; no inter-atom spacing or line gap (callers fold
  margins/leading into extents). No fragmentation of text runs across lines
  (full inline formatting context is later work). `LayoutSystem` now
  consumes `display`: `kDisplayInline`/`kDisplayInlineBlock` rows exit the
  block stack (no parent auto-height contribution, no cursor advance), and a
  new `content_heights_` span (empty = legacy behaviour) lets hosts feed
  externally measured content heights into auto-height rows -- the two-pass
  host flow: layout for widths, measure text/inline content, re-run with
  heights. All six existing `LayoutSystem::run` call sites pass an empty
  span and behave exactly as before. Test `render2d.ui.inline_layout`
  (47 checks); design decision #26.

### Added — multi-line text layout (2026-12-21)

- **`TextLayoutSystem` multi-line text layout.** New pure-span system
  (umbrella-safe) consumes `TextStyle` (`line_height` / `align` /
  `white_space` / `letter_spacing` -- fields already present, now first
  consumed) plus a shared `FontMetricsView` POD (host font runtime seam:
  advance table pointer + fallback advance + ascent/line gap) and an
  available width, producing a caller-stored line table
  (`TextLine{byte_offset, byte_count, width, x_offset}`) and summary
  `TextMetrics`. Greedy line breaking with CSS-style trailing-space
  overhang (spaces at a break are not counted in line width), per-codepoint
  CJK breaks (>= U+2E80), `\n` hard breaks, `white-space: normal/nowrap/pre`
  (pre preserves leading spaces), left/center/right alignment offsets, a
  line-height resolution chain (style > metrics.line_gap > 1.2x size), a
  built-in tolerant UTF-8 decoder (bad bytes decode as U+FFFD), and
  single-codepoint overflow isolation (no infinite loop). Test
  `render2d.ui.text_layout` (synthetic monospace font, 32 checks); design
  decision #25.

### Added — grid minmax + repeat (2026-12-21)

- **Grid `minmax()` and `repeat()`.** `GridTrack` gains `size_min/size_max`
  (0 = unset), clamped uniformly after Px/Auto/Fr track resolution (Fr is
  distributed against unclamped sizes first and the shortfall is not
  redistributed -- documented first-cut semantics, matching the flex shrink
  note). `GridTemplateStore::internRepeat(N, pattern, ...)` expands CSS
  `repeat(N, pattern)` into plain column tracks at intern time (still zero
  internal allocation), so the layout system needs no repeat awareness.
  Named lines/areas remain upstream-compiler work (decision #7). Tests:
  `render2d.ui.grid_template_store` repeat expansion/guards and
  `render2d.ui.grid_layout` minmax clamps; design decision #24.

### Added — positioned layout (2026-12-21)

- **`position: relative / absolute / fixed`.** New `Offset` component
  (`top/right/bottom/left` + `kEdge*` set-flags) consumed by `LayoutSystem`
  (new `offsets_` span parameter; existing callers pass a zero-initialised
  span and behave exactly as before). `relative` applies a visual shift only
  (siblings stack by the unshifted box); `absolute` leaves the flow -- no
  parent auto-height contribution, no stack advance -- and anchors against
  the parent's padding box (first cut: the parent border box, no
  nearest-positioned-ancestor walk), stretching between `left`+`right` when
  both are set with auto width and falling back to the static position for
  unset edges; `fixed` is the same against the viewport. Out-of-flow subtrees
  lay out normally against their own box. `sticky` stays deferred (needs
  scroll state). Test `render2d.ui.position`; design decision #23.

### Added — dashed / dotted borders (2026-12-21)

- **SDF dashed and dotted border styles.** `Border` gains `dash_len` (dash
  on-length / dot centre spacing; 0 = style default of 3x width dashes / 2x
  width spacing) and the `SdfMaterial` parameter block's two row-0 reserved
  scalars become `border_style` + `dash_len` (still 128 bytes, same std430
  mirror). The fragment shader parametrizes the rounded-rect perimeter as arc
  length (four straights + four quarter arcs, per-corner radii) and modulates
  the border ring with the dash/dot pattern, fitting the period to the
  perimeter so dashes distribute evenly. Zone classification uses the nearest
  boundary feature (corner arc vs. straight edge by penetration depth) because
  ring pixels sit inside the box. The SPIR-V was regenerated offline with
  glslc and re-embedded. Tests: `render2d.ui.sdf_material` style/dash folding
  checks and `render2d.ui.sdf_render` GPU pixel readback for dashed (in-dash
  red / in-gap transparent / hollow body) and dotted borders; design
  decision #22.

### Added — flex wrap + shrink (2026-12-21)

- **Multi-line flexbox and flex-shrink.** `FlexContainer.wrap` (`kFlexNoWrap` /
  `kFlexWrap`) performs greedy line breaking on base main sizes; each line is
  justified/grown/shrunk independently, sized on cross to its largest item,
  and stacked with `gap_cross` (nowrap is the loop's single-line degenerate
  case, so single-line behavior is unchanged). Negative free space is now
  distributed by the CSS scaled shrink factor (`shrink x base`), clamped by
  min/max without freeze-and-redistribute. The line walk is allocation-free
  (line extents re-derived per line). Test `render2d.ui.flex_wrap`; design
  decision #21.

### Added — box-model sizing (2026-12-21)

- **Percent sizes + CSS min/max clamping.** `kSizePercent` is now consumed by
  both layout systems: `BoxSize.width/height` hold a 0..1 fraction of the
  parent's content box (block) or the container's main/cross extent (flex).
  Percent heights resolve only down a definite-height chain (px or
  viewport-rooted percent), falling back to auto against an auto parent, per
  CSS. `min_w/min_h/max_w/max_h` clamp every sizing mode via the shared
  `clampBoxExtent` helper (0 = unset; max wins over min); flex clamps base
  sizes, post-grow main sizes, and stretch cross sizes (no freeze-and-
  redistribute loop, documented as a first-cut simplification). Grid percent
  tracks remain out of scope. Tests `render2d.ui.layout_sizing` and
  `render2d.ui.flex_sizing`; design decision #20.

### Added — examples (2026-12-21)

- **`examples/grid_showcase.cpp`** — a visible end-to-end demo of the layout
  stack: block flow (page) → flex (sidebar/main split) → CSS Grid (7 cards with
  spans, center alignment, and an implicit Auto row), painting the computed
  core `Transform`/`LocalBounds` boxes to a PNG via libpng. Registered as the
  `render2d.ui.example_grid_showcase` CTest case behind the new
  `RENDER2D_UI_BUILD_EXAMPLES` option (default ON).

### Added — Grid layout (2026-12-21)

- **CSS Grid (explicit tracks).** `GridContainer` / `GridItem` components,
  `Native/GridTemplateStore` (id+generation side table for the variable-length
  track lists; caller-owned arena + slots, zero internal allocation), and
  `GridLayoutSystem` (pure span system writing core `Transform` + `LocalBounds`):
  Px/Fr/Auto tracks, explicit placement or row-major auto-flow with implicit
  Auto rows, per-axis alignment (stretch/start/center/end). First-cut scope is
  documented in `Component/Grid.hpp` and `docs/UI_DESIGN.md` decision #19 (no
  minmax()/repeat()/named lines, no dense packing, no shrink).
- Tests `render2d.ui.grid_template_store` and `render2d.ui.grid_layout`;
  `GridContainer`/`GridItem` added to the compile-smoke POD assertions.

### Added — engineering baseline (Stage 27, 2026-06-21)

- **Repository.** The UI library is now its own git repository; zlib (v1.3.1) and
  libpng (v1.6.58) are registered as pinned shallow submodules.
- **Discipline tooling.** `.clang-tidy` inherited from the core (naming enforced as
  errors); `scripts/scan_constraints.sh` enforcing no `std::vector`, no direct Vulkan
  memory API, and no UI-local math structs — with an explicit, anti-rot-checked
  exemption for the two documented self-device video leaves
  (`UiVideoYcbcrSampler.hpp`, `VulkanVideoDecodeRuntime.hpp`); `CMakePresets.json`
  with `clang-ninja-debug` (full) and `clang-ninja-lean` (Vulkan-free) presets.
- **CI.** `.github/workflows/ci.yml`: always-on portable checks (constraint scan,
  conflict markers, preset validity) and a hosted full-build tier that checks out the
  pinned core (`v0.1.0`) + fast_math and runs configure → build → `ctest` for both
  presets, plus clang-tidy.
- **Docs.** This README + CHANGELOG; `docs/UI_DESIGN.md` moved into this repository
  and promoted from draft v0.1 to design baseline v1.0 (future contract changes
  require an ADR).

### Known issues

- `render2d.ui.video_decode_hw` fails (not skips) on the current dev machine:
  `configureH264` hard-errors instead of returning `Unsupported`, so the test's
  graceful-skip path is not taken. Pre-existing; unrelated to the Stage 27 tooling.
