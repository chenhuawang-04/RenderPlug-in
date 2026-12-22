# Render2D::UI 组件库设计案

> 状态：设计基线 v1.0 ·日期：2026-06-21（由草案 v0.1（2026-06-20）升级：组件/系统/原生 runtime 已按本文落地，
> 后续契约变更须经 ADR 并同步本文；本文随 `2D/ui` 仓库版本化）
> 基座：Render2D（C++23 header-only `INTERFACE` 库，Vulkan-native 2D 渲染模块）
> 命名空间：`Render2D::UI`

---

## 0. 一句话愿景

**没有"标签"，只有"实体 + 组件"。**

- 每一个 HTML 元素（`<div>` `<button>` `<img>` …）退化为一个**裸实体（Entity）**。
- 区分一个实体"是什么"的，不再是 tag 名字，而是它**身上挂了哪些组件**。
- 每一条 CSS 属性（或一组内聚的属性）退化为一个 **Strict-POD 组件**。
- 文字 / 图像 / 视频 / 音频作为额外的**多媒体内容组件**补全现代 HTML 的表达力。
- `id` / `class` / `name` 作为 **Tag 组件**，用于选择器、特效与查询。
- HTML 的"内层元素事件触发外层"（事件冒泡）这一**树形语义**，用 ECS 的扁平化思想还原为**父链数据 + 一次线性上行遍历**。

这一层完全建立在 Render2D 之上：`Render2D::UI` **依赖** `Render2D` 核心，核心**完全不知道** UI 的存在（符合核心 `CLAUDE.md` 中"UI 是宿主引擎的活、不在核心范围内"的边界）。

---

## 1. 与 Render2D 核心一致的硬约束（继承，不可违反）

UI 组件必须遵守核心同样的纪律，否则无法干净地下沉到核心渲染流：

1. **Strict POD**：`is_trivial && is_standard_layout && is_trivially_copyable && is_aggregate`。
   - ❌ 不得有 `std::string` / `std::vector` / `std::span` 成员、构造/析构/虚函数/RAII。
   - 成员只能是 `U32` / `I32` / `U64` / `float` / 定长数组 / 核心 POD 数学类型（`Vec2`/`Mat3`/`Aabb2`）。
2. **颜色一律打包**为 `U32 color_rgba8`（与核心 `Sprite::color_rgba8` 同构）。
3. **资源 / 字符串 / 变长数据一律用 `id + generation` 句柄**，实体绝不直接持有资源；变长数据放在 Native 侧的边表（side table）里（与核心 `TextureRef`/`MaterialRef` 同构）。
4. **System 无状态**：`std::span<const T>` 进、`std::span<T>` 出，返回 `SystemResult`，热路径不分配、不碰 ECS 存储、不调 Vulkan。
5. **命名约定**（`.clang-tidy` 强制，warnings-as-errors）：
   - 类型/命名空间/枚举值 `UpperCamelCase`；成员/变量 `lower_snake_case`；
   - 函数参数尾下划线 `xxx_`；常量 `k` + `UpperCamelCase`。
6. **内存**：UI 自有动态数组用 `Render2D::McVector<T>`，**绝不引入 `std::vector`**。

### 1.1 UI 组件保留 `<Provider, Dim>` 模板（已定）

与核心**完全对齐**：每个 UI 组件都是 `template<class Provider, class Dim> struct Xxx`。

- **理由（已拍板）**：UI 系统要**直接读写核心组件**（`Render2D::Transform<Provider, Dim>` 等，§1.3），
  Provider/Dim 这两个编译期 tag 必须**贯穿到底**,UI 系统才能直接实例化并写同一 tag 的核心模板组件,无需任何翻译。
- 当前唯一合法实例化仍是 `VulkanNativeProvider + Dim2`，由 `SupportedRenderDomain<Provider, Dim>` 门控。
- UI 本地 concept `UiComponent<Provider, Dim, T>`（语义同核心 `StrictPodComponent`）守住 POD 红线，
  并复用核心的 `SupportedRenderDomain` 做域门控——与核心 `ComponentTraits` 写法一致。

> 因此下文 §2 所有 `struct Xxx { ... }` 都应读作 `template<class Provider, class Dim> struct Xxx { ... }`；
> 为减少噪音，字段级草案省略了模板头与 `ComponentTraits` 特化，但落地时每个组件都按核心范式补齐
> （前向声明进 `ComponentFwd.hpp`、特化 `UiComponentTraits<Provider, Dim, T>`）。

### 1.2 这是一个纯组件库：不含 ECS、不管生命周期（已定）

`Render2D::UI` **只提供组件(数据)与系统(纯函数)**，是一个**通用组件库**：

- ❌ **不自带 ECS 存储**、不做实体创建/销毁、不管理生命周期、不持有"世界"对象。
  这些一律是**宿主的职责**——和核心把 ECS 列为"out of scope、宿主引擎的活"完全同一立场。
- ✅ **生产环境**直接对接宿主引擎的 ECS。
- ✅ **测试环境**直接复用 **Render2D 已提供的薄测试 ECS**（`Render2D` 的 `tests/support/MiniEcs.hpp` / `HostLikeEcs`），
  不在 UI 库里另造一套。
- 所有 UI 系统**只吃 `std::span`**，对"实体从哪来、怎么存"一无所知——这正是它能同时跑在测试 ECS
  与宿主 ECS 上的原因。
- 推论：组件里的 `parent` / `first_child` 等只是**实体 id 引用(数据)**，UI 库**不负责**在增删实体时维护这些链接的一致性——那是宿主 ECS / 场景层的事；UI 库只**消费**已经建立好的层级关系。

### 1.3 直接复用核心渲染组件，不做翻译 / 无 Bridge（已定，最重要）

UI 实体**直接携带核心的渲染组件**(`Render2D::Transform` / `LocalBounds` / `Sprite` / `Text` / `RenderLayer` / `WorldTransform`)，UI 系统**就地写入**这些核心组件;核心渲染流水线随后**零改动、零胶水**地消费同一批组件。**不存在中间翻译类型,也不存在 Bridge / Lowering 模块。**

- **核心渲染器是消费者,不是作者**:`Transform→Bounds→Culling→…→Sprite→Batch` 把*已填好值*的核心组件变成像素。它不知道这些值从哪来——位置、尺寸、颜色、事件全是上层算出来的。**UI 系统就是"算出这些值并写进核心组件"的那层。**
- **三分**:
  - **复用(输出)**:核心已有概念的,直接读写核心组件——位置/尺寸 → `Transform`+`LocalBounds`;填充/背景 → `Sprite`;文本 → `Text`;z序 → `RenderLayer`;含 skew 的变换 → `WorldTransform.affine`(Mat3)。
  - **UI 独有(输入)**:核心没有概念的——层级、tag、盒模型(`BoxSize`/`Padding`/`Margin`/`Border`/`LayoutMode`)、CSS 输入(`Opacity`/`Visibility`/`Background` 作为 CSS 简写)、事件(`Interactable`/`EventMask`/`InputState`)。它们是**输入**,不是任何核心类型的副本。
  - **删除**:`ComputedLayout`(=`Transform`+`LocalBounds`)、`UiTransform`(=`Transform`/`WorldTransform`)、`UiToCoreLowering` Bridge 模块。
- **依赖方向**仍单向 `Render2D::UI` → `Render2D`;核心零感知。`<Provider,Dim>` 贯穿到底(§1.1)正是为了让 UI 系统能直接实例化并写核心模板组件。
- **一个元素 → 多个图元(1:N)**:一个 CSS 盒子常要画 背景+边框+阴影,但一个实体只挂一个 `Sprite`。**方案 A(已定)**:单 `Sprite` 方块 + 把 border/圆角/阴影/渐变塞进 `SpriteMaterialBinding` 的材质参数,片元用 SDF 画(现代 UI 渲染器的标准做法,1:1、无生命周期问题)。文本天然走核心 `Text`(同一实体同时挂 `Sprite`+`Text`,ECS 合法)。

---


## 2. 组件总目录（CSS = 组件）

所有组件位于 `Render2D::UI`，按域分文件。下面给出**字段级草案**（最终以代码为准）。
约定：`*_mode` / `*_flags` 字段是打包的枚举/位标志；`kNoEntity = 0xFFFFFFFF` 作为实体哨兵。

### 2.1 身份与层级（扁平化的骨架）—— `Component/Hierarchy.hpp`

这是整套扁平化方案的核心。树不再以指针/嵌套存在，而是以**组件数据**存在。

```cpp
namespace Render2D::UI {

// 每个 UI 实体必挂。承载实体自身的稳定标识。
struct Node {
    U32 entity_id;        // 在 UI 世界内的稳定 id
    U32 generation;       // 槽位复用检测（与核心 id+generation 同构）
    U32 flags;            // bit: enabled / visible_self / dirty_layout / dirty_style ...
};

// 扁平化的树：只用「父链 + 兄弟双链 + 预计算 depth」表达层级。
// 关键：冒泡只需要「向上的父链」，所以 parent 是一等公民；
//      children 用侵入式链表（first_child / next_sibling）表达，避免 POD 里放变长数组。
struct Hierarchy {
    U32 parent;           // 父实体 id；根节点为 kNoEntity
    U32 first_child;      // 头孩子；无则 kNoEntity
    U32 last_child;       // 尾孩子（便于 append）
    U32 next_sibling;     // 下一个兄弟
    U32 prev_sibling;     // 上一个兄弟
    U32 child_count;      // 直接子节点数（缓存）
    U32 depth;            // 根=0，预计算；用于「按深度排序的线性遍历」与路径长度上界
    U32 flags;
};
```

> **为什么这样就够了**：HTML 嵌套的语义需求只有两类——
> (a) **布局**需要"自顶向下"遍历 → 用 `first_child/next_sibling` 或"按 `depth` 升序的线性扫描"；
> (b) **事件冒泡**需要"自底向上"遍历 → 用 `parent` 直接上行。
> 两者都不需要把"子集合"塞进组件里，从而保住 POD。详见 §4。

### 2.2 Tag 组件（ID / CLASS / NAME）—— `Component/Tag.hpp`

**id / class / name 在本库里就是裸数字 `U32`（已定）。**
编辑器里作者写的是字符串（`#main`、`.card`），但字符串→数字的 lowering 是**另一个编译器项目**的职责；
到了运行时（也就是本库看到的一切），它们**全部已经是数字 id**。因此：

- 本库**没有 `StringInternTable`、不做任何字符串处理**，把这些字段当普通整数比较即可。
- 选择器匹配 = 比两个 `U32` 是否相等，极快、无碰撞、无查表。
- **测试也直接用数字** id/class/name，不出现字符串。

```cpp
struct ElementId {                 // #id，文档内唯一
    U32 id;                        // 编译器已 lower 成的数字 id（0 = 无）
};

struct ClassList {                 // class="..."
    static constexpr U32 kMaxClasses = 8;
    U32 class_id[kMaxClasses];     // 定长，最多 8 个；没有溢出路径
    U32 count;                     // 实际数量；count > kMaxClasses 视为非法输入（报错）
};

struct Name {                      // name=...（表单/查询语义）
    U32 name;                      // 数字 id（0 = 无）
};
```

### 2.3 盒模型与布局 —— `Component/BoxModel.hpp`

```cpp
struct BoxSize {
    float width;  float height;
    float min_w;  float min_h;
    float max_w;  float max_h;
    U32 width_mode;   // Px / Percent / Auto / FitContent ...
    U32 height_mode;
};

struct Padding { float top, right, bottom, left; };
struct Margin  { float top, right, bottom, left; }; // 允许负值；auto 由 flags 表达

struct Border {
    float width_top, width_right, width_bottom, width_left;
    U32   color_rgba8;
    U32   style;      // None / Solid / Dashed / Dotted
};

struct BorderRadius { float tl, tr, br, bl; }; // 像素或百分比由 flags 决定

struct LayoutMode {
    U32 display;      // Block / Inline / InlineBlock / Flex / Grid / None
    U32 position;     // Static / Relative / Absolute / Fixed / Sticky
    U32 box_sizing;   // ContentBox / BorderBox
    U32 overflow_x;   // Visible / Hidden / Scroll / Clip
    U32 overflow_y;
};

struct Offset {       // position!=static 时生效
    float top, right, bottom, left;
    U32 edge_flags;   // 哪些边是 auto / 已设置
};

struct ZIndex { I32 value; }; // 下沉到核心 RenderLayer / sort_key
```

### 2.4 Flex / Grid —— `Component/Flex.hpp`

```cpp
struct FlexContainer {
    U32 direction;    // Row / RowReverse / Column / ColumnReverse
    U32 justify;      // FlexStart / Center / SpaceBetween / SpaceAround / SpaceEvenly ...
    U32 align_items;  // Stretch / FlexStart / Center / FlexEnd / Baseline
    U32 wrap;         // NoWrap / Wrap / WrapReverse
    float gap_main;
    float gap_cross;
};

struct FlexItem {
    float grow;
    float shrink;
    float basis;      // 负值表示 auto
    U32   align_self; // Auto + 同 align_items 取值
    U32   order;
};
```

> Grid 的 `grid-template-*` 是变长的 → 走边表句柄（`GridTemplate { U32 template_handle; }`），列入 §11 第二批。

### 2.5 视觉外观 —— `Component/Visual.hpp`

```cpp
struct Background {
    U32   color_rgba8;
    U32   texture_id;          // 背景图（来自图像组件解码结果）
    U32   texture_generation;
    U32   repeat;              // NoRepeat / RepeatX / RepeatY / Repeat
    U32   size_mode;           // Auto / Cover / Contain / Stretch
    float pos_x, pos_y;
};

struct Opacity { float value; };          // 0..1，下沉时折进 rgba 的 alpha

struct BoxShadow {
    float offset_x, offset_y, blur, spread;
    U32   color_rgba8;
    U32   flags;               // bit0: inset
};

struct Outline {
    float width, offset;
    U32   color_rgba8;
    U32   style;
};

struct Gradient {              // 定长 4 个色标；更多走边表
    U32   type;                // Linear / Radial / Conic
    float angle;
    U32   stop_color[4];
    float stop_pos[4];
    U32   stop_count;
};

struct Visibility { U32 visible; }; // visible / hidden（占位但不绘）；区别于 display:none
```

> `border-radius` / `box-shadow` / `gradient` / `filter` 需要片元着色器支持。**更正**:核心
> `SpriteMaterialBinding` 只是*绑定*(material_id/pipeline_id),**不携带材质参数**,且核心**无任何 SDF
> 着色器**、Render2D 只读。故由 UI 库自持参数块与管线:`MaterialResolveSystem` 把这些 CSS 输入物化成
> UI 侧 `SdfMaterial`(扁平 std430 参数块),门控 `Native::UiSdfRenderRuntime` 用自带 SDF 着色器在 GPU 上画
> (同 PNG 的 CPU 解码→门控 GPU 上传两段式;§10、决策 #15)。

### 2.6 变换 —— 直接用核心 `Transform` / `WorldTransform`（无 UI 类型）

**不再有 `UiTransform`**(§1.3)。元素的平移/旋转/缩放由 `LayoutSystem`/动画系统直接写核心 `Render2D::Transform`(position/rotation/scale);CSS `transform` 含 **skew** 时(核心 `Transform` 无 skew)直接写核心 `Render2D::WorldTransform.affine`(Mat3)。`transform-origin` 在系统内换算,不单独存组件。


### 2.7 过渡与动画 —— `Component/Animation.hpp`

```cpp
struct Transition {
    U32   property_mask;  // 监听哪些属性变化（位掩码：Opacity/Transform/Background...）
    float duration;
    float delay;
    U32   easing;         // Linear / EaseIn / EaseOut / EaseInOut / Cubic(handle)
};

struct Animation {
    U32   keyframe_set;   // 句柄 -> Native 侧 KeyframeStore（@keyframes 是变长的）
    float duration;
    float delay;
    U32   iteration;      // 次数；0xFFFFFFFF = infinite
    U32   direction;      // Normal / Reverse / Alternate / AlternateReverse
    U32   easing;
    U32   play_state;     // Running / Paused
    float elapsed;        // 由 AnimationSystem 推进（时间状态，仍是 POD）
};
```

### 2.8 排版 —— `Component/Typography.hpp`

对接核心已有的 Stage 19 文本子系统（`Text` / `GlyphRun` / `FontRef` …）。

```cpp
struct TextStyle {
    U32   font_ref_id;
    U32   font_generation;
    float font_size;
    U32   weight;          // 100..900
    U32   style;           // Normal / Italic / Oblique
    U32   color_rgba8;
    float line_height;
    float letter_spacing;
    float word_spacing;
    U32   align;           // Left / Right / Center / Justify
    U32   decoration;      // None / Underline / LineThrough / Overline（位标志可叠加）
    U32   transform;       // None / Uppercase / Lowercase / Capitalize
    U32   white_space;     // Normal / NoWrap / Pre / PreWrap / PreLine
    U32   overflow;        // Clip / Ellipsis
};
```

### 2.9 多媒体内容组件（"这个实体承载什么"）—— `Component/Media.hpp`

它们只持有句柄；真正的解码 / 解复用 / 播放在 Native 运行时里完成（实体绝不持资源，符合核心铁律）。

```cpp
struct TextContent {              // 文字内容（区别于 TextStyle 的"怎么画"）
    U32 text_handle;             // -> Native 侧 TextBuffer（UTF-8，变长）
    U32 byte_length;
    U32 codepoint_count;
    U32 flags;                   // 是否可选中 / 富文本等
};

struct ImagePng {                // 默认先只做 PNG
    U32   asset_id;              // 源 PNG 资产句柄
    U32   asset_generation;
    U32   texture_id;            // 解码后纹理（id+generation）
    U32   texture_generation;
    U32   natural_width;         // 原始像素尺寸
    U32   natural_height;
    U32   load_state;            // Unloaded / Loading / Ready / Failed
    U32   flags;
};

// 视频（VideoMp4）暂不做 —— 见 §10 延后批次。接口位置预留，第一/二批不实现。

struct AudioClip {
    U32   asset_id;
    U32   asset_generation;
    float volume;                // 0..1
    float playback_pos_s;
    float duration_s;
    U32   play_state;
    U32   loop_flag;
    U32   flags;
};
```

> 配套 Native 运行时：`PngDecodeRuntime` / `AudioRuntime`（`Mp4DecodeRuntime` 延后）。
> 图像帧→纹理走核心既有的上传环（`UploadCommand` / `VulkanUploadRingRuntime`），bump `texture_generation`，下游 sprite 自然刷新；这天然复用了核心"id+generation 失效检测"。

### 2.10 交互与事件 —— `Component/Interaction.hpp`

```cpp
struct Interactable {
    U32 pointer_events;   // Auto / None（none 则跳过命中测试）
    U32 hit_shape;        // Rect / RoundedRect / Circle / AlphaMask
    U32 flags;
};

struct EventMask {
    U32 bubble_mask;      // 在「冒泡阶段」监听的事件类型位掩码
    U32 capture_mask;     // 在「捕获阶段」监听的事件类型位掩码
    U32 handler_set;      // -> Native 侧回调表句柄（回调本身不是 POD）
    U32 flags;
};

struct InputState {       // 由事件系统写、样式系统读 —— 支撑 :hover/:active/:focus 伪类
    U32 state_flags;      // Hovered / Pressed / Focused / Disabled / Checked ...
    U32 hover_path_flags; // 是否因「后代被 hover」而间接 hover（CSS 祖先 :hover 语义）
};
```

### 2.11 布局产出 —— 直接写核心 `Transform` + `LocalBounds`（无 UI 类型）

**不再有 `ComputedLayout`**(§1.3)。`LayoutSystem` 把算出的世界位置写进核心 `Render2D::Transform.position`(平移,TRS 其余为单位),把盒子尺寸写进核心 `Render2D::LocalBounds.bounds`(局部 `Aabb2`,原点在左上角 `(0,0)`-`(w,h)`)。世界矩形由**核心 `BoundsSystem`** 从 `Transform`+`LocalBounds` 算出 `WorldBounds`,`HitTestSystem` 直接读它。内容盒 = `LocalBounds` 减去 `Padding`,按需在系统内现算,不单独存。


---

## 3. 实体 = "HTML 元素"的还原

不再有 `<div>`。一个实体"是"什么，由它的组件组合决定。示例对照：

| 传统 HTML | 实体携带的组件组合 |
|---|---|
| `<div class="card">` | `Node` `Hierarchy` `ClassList` `LayoutMode` `BoxSize` `Padding` `Margin` `Background` `Border` `BorderRadius` |
| `<img src="a.png">` | `Node` `Hierarchy` `BoxSize` `ImagePng`（解码后产 `Background`/sprite） |
| `<button id="ok">OK</button>` | `Node` `Hierarchy` `ElementId` `LayoutMode` `BoxSize` `Background` `Border` `TextStyle` `TextContent` `Interactable` `EventMask` `InputState` |
| `<audio src="a.mp3">` | `Node` `Hierarchy` `AudioClip` |
| 纯文本节点 | `Node` `Hierarchy` `TextStyle` `TextContent` |

**好处**：增删能力 = 增删组件；查询"所有可点击的卡片" = 对 `(ClassList, Interactable)` 做 archetype 查询。没有 tag 继承体系，没有虚函数派发。

---

## 4. 核心难题：扁平化下的"内层触发外层"（事件冒泡）

### 4.1 问题本质

在树形引擎里，"内层元素的事件触发外层处理器"是**隐式**的——它就是函数调用栈：处理完子节点的 handler，调用栈回到父节点继续。
ECS 是**扁平数组**，没有调用栈式的嵌套，组件之间没有指针穿插。那"内层→外层"怎么发生？

### 4.2 扁平化思路：把"嵌套关系"变成"数据"，把"冒泡"变成"一次上行线性遍历"

冒泡在语义上**只需要"向上的祖先链"**。而祖先链恰好就是 `Hierarchy.parent` 的反复跟随。所以：

> **关键洞见**：树形引擎用调用栈隐式表达冒泡；ECS 用 `parent` 链 + 预计算 `depth` **显式**表达。
> 冒泡不需要"子集合"，只需要"父链"，因此完全不破坏 POD，也不需要堆上指针追逐。

### 4.3 事件路由算法（`EventRouteSystem`，无递归、无堆遍历）

输入：一个指针/键盘事件 + 命中点。全程在扁平 span 上操作。

```text
1) 命中测试 (HitTestSystem)
   遍历所有 (核心 WorldBounds, Interactable) 且 pointer_events!=None 的实体，
   用 world rect / 形状测试命中，按 z（ZIndex / 核心 sort_key）取「最上层」实体 = target。

2) 构建传播路径 (沿 parent 上行，O(depth))
   path[0] = target
   e = target
   while (Hierarchy[e].parent != kNoEntity):
       e = Hierarchy[e].parent
       path.push(e)        // path 是定长栈缓冲；上界 = max_depth（已知，见下）
   // path = [target, parent, grandparent, ..., root]

3) 捕获阶段 (Capture, 外 → 内)：逆序遍历 path（root → target）
   for e in reverse(path):
       if EventMask[e].capture_mask & event.type:
           dispatch(e, Capture)         // 记账到事件结果，不直接调用用户代码于热路径
           if event.stop_propagation: return

4) 目标阶段 (Target)：
   dispatch(target, AtTarget)

5) 冒泡阶段 (Bubble, 内 → 外)：正序遍历 path（target → root）  ← 这就是「内层触发外层」
   for e in path:
       if EventMask[e].bubble_mask & event.type:
           dispatch(e, Bubble)
           if event.stop_propagation: return
```

- **`stopPropagation()`**：在事件记录上置位 → 循环立即 `return`，上层不再收到。
- **`preventDefault()`**：同理置位，供默认行为系统（如链接跳转、表单提交）查询。
- **`dispatch` 不在热路径直接执行用户回调**：System 保持无状态/无副作用，它只把
  `(entity, phase, event)` 三元组写进**输出 span**（一个 `DispatchedEvent` 流）；
  回调的实际执行由 Native 侧 `handler_set` 表在 System 之外消费。这保住了"System 不产生外部副作用"的纪律。

### 4.4 为什么不存 children 也能做布局（自顶向下）

布局需要自顶向下。两种等价手段，二选一或并用：

- **侵入式链表**：`first_child` → `next_sibling` 链，DFS/BFS 不用堆分配。
- **按 depth 排序的线性扫描**（推荐主路径）：把实体按 `Hierarchy.depth` 升序排一次（核心已有 `SortSystem` 的同款思路），则"父一定排在子之前"。布局只需对 span 从前往后扫一遍，父的核心 `Transform`/`LocalBounds` 必已就绪。**纯线性、缓存友好、零递归**——这正是 ECS 扁平化相对树遍历的性能红利。

### 4.5 路径缓冲的上界（避免变长/分配）

`depth` 已预计算，UI 世界维护一个 `kMaxUiDepth`（如 64）。传播路径用定长栈数组 `U32 path[kMaxUiDepth]`，**永不堆分配**，超限则按错误（`SystemStatusCode::InvalidInput`）拒绝——与核心"U32 上界 + 拒绝超限输入"的风格一致。

### 4.6 顺带解决的两个"嵌套副作用"

1. **祖先 `:hover` 语义**（CSS 里 hover 子元素，祖先也算 hover）：在第 2 步得到 path 后，
   对 path 上每个实体置 `InputState.hover_path_flags`，下一帧 `StyleResolveSystem` 即可应用祖先的 `:hover` 规则。一次上行遍历顺手完成，无需额外结构。
2. **外层遮挡内层的命中错位**：命中测试按 z 取最上层，避免"外层背景吃掉了内层按钮的点击"。

---

## 5. 样式解析与层叠（CSS 选择器如何落到组件上）

两种模型，**推荐"解析期物化"模型**：

- 选择器只是**作者侧的书写便利**。**第一批只支持 `#id` 与 `.class` 两种选择器**（已定）；
  `:hover`/`:active`/`:focus` 等伪类、后代/子代组合选择器**第一批延后,批 2 已补上**（`InputState` 组件第一批先就位、解析器不消费,批 2 起消费它做伪类匹配；属性选择器与祖先伪类如 `.menu:hover .item` 仍延后。见下、§10 与决策 #13）。
- `StyleResolveSystem` 是一个独立 pass：读取样式表资产（规则集）+ 实体的 `ElementId` / `ClassList`，
  **按数字 id 相等做匹配**（id/class 在运行时都是 `U32`，§2.2），按**特异性/层叠**计算出胜出值，
  然后**把具体的样式组件写/覆盖到实体上**（如直接写出最终的 `Background` / `BoxSize` / `TextStyle`）。
- 此后所有下游系统**只读具体组件**，热路径里**没有任何选择器匹配**。

> 收益：选择器匹配是离散的、可增量的（只有 dirty 实体重算）；渲染/布局/命中热路径保持纯数据。这与核心"系统只吃 POD span"的哲学一致。

层叠优先级（高→低）：`!important` > 内联值（直接挂在实体上的）> 特异性 > 源序 > 继承值 > 初始值。**批 2 起特异性按 CSS `(id,class,type)` 位值打包进一个 `U32`**,后代/子代组合选择器把复合中各简单选择器的特异性**相加**（`.menu .item` 高于裸 `.item`），伪类按一个 class 级计入；**内联自成一个层叠层**,故再高特异性的复合也不会越过实体自带的内联值。`!important` 用规则句柄上的 flag 表达。（属性选择器进入层叠仍是后续批次的事。）

---

## 6. 系统流水线（镜像核心的 staged pipeline）

全部 `span<const T>` → `span<T>`、无状态、热路径不分配：

```text
StyleResolveSystem   选择器(#id/.class) + 层叠 → 物化具体样式输入(+ 直接写核心 Sprite.color / RenderLayer)
        ↓
LayoutSystem         BoxModel + Hierarchy → 直接写核心 Transform + LocalBounds（按 depth 升序线性扫描）
        ↓
UiTransformSystem    Transform2D（CSS transform 含 skew；核心 Transform 是 TRS，无法表达剪切）
                     → 后乘进核心 WorldTransform.affine（在核心 TransformSystem 之后、BoundsSystem 之前；就地）
        ↓
[核心 BoundsSystem]  核心 Transform + LocalBounds → 核心 WorldBounds        ← 复用,非 UI 系统
        ↓
HitTestSystem        指针 + 核心 WorldBounds → target 实体
        ↓
EventRouteSystem     §4 的捕获/目标/冒泡，输出 DispatchedEvent 流
        ↓
PaintSystem          Background/Opacity/Visibility → 直接写核心 Sprite
                     TextStyle + TextContent       → 直接写核心 Text
        ↓
MaterialResolveSystem  Border/BorderRadius/BoxShadow/Gradient + 核心 LocalBounds
                     → UI 侧 SdfMaterial 参数块(圆角钳制/%解析/特征旗标);
                       门控 Native::UiSdfRenderRuntime 在 GPU 上以 SDF 片元着色器消费
        ↓
AnimationSystem /
TransitionSystem     按 dt 推进 → 回写核心 Transform / Sprite / 样式输入（驱动下一帧重解析）
```

UI 系统的输出**就是**核心组件,所以直接交给 **Render2D 核心既有流水线**(零胶水):
`Transform → Bounds → Culling → CommandBuild → DrawCommand → SpriteInstance → Batch → Encode → Submit`（文本走 `TextDirty → GlyphRunBuild → … → GlyphBatch`）。

---

## 7. 与核心的关系：直接复用核心组件（无 Bridge）

**没有 Bridge / Lowering 层。**(决策见 §1.3) UI 系统直接读写核心组件:

| UI 系统 | 直接写入的核心组件 |
|---|---|
| `LayoutSystem` | `Transform`(world 平移) + `LocalBounds`(盒子尺寸) |
| `PaintSystem` | `Sprite`(填充色 + 纹理,opacity 折进 alpha) |
| (batch 2) Paint 材质 | `SpriteMaterialBinding`(border/圆角/阴影/渐变) |
| (batch 2) 文本 | `Text` |
| `StyleResolveSystem` | 物化 CSS 输入;颜色/层级可直接写 `Sprite`/`RenderLayer` |

- 依赖方向：`Render2D::UI` → `Render2D`（单向）。**核心零改动、零感知**。
- `<Provider,Dim>` 贯穿到底(§1.1)使 UI 系统能直接实例化并写核心模板组件——这正是"无需翻译"的前提。
- 这也正是核心 `CLAUDE.md` 设想的合并方式：UI 作为宿主侧上层,直接生产核心渲染契约要求的组件。

---

## 8. 变长数据的统一处置（POD 红线的总规则）

凡是变长的，组件只存 `handle(id+generation)`，实体放 Native 边表：

| 变长数据 | 组件字段 | Native 边表 |
|---|---|---|
| 文本内容(UTF-8) | `TextContent.text_handle` | `TextBuffer` |
| `@keyframes` | `Animation.keyframe_set` | `KeyframeStore` |
| grid 模板 | `GridTemplate.template_handle` | `GridTemplateStore` |
| 事件回调 | `EventMask.handler_set` | `HandlerTable` |
| PNG/音频源 | `*.asset_id` | `PngStore` / `AudioStore` |

全部沿用核心 `id+generation` 失效检测：槽位复用后旧句柄因 generation 不符而被拒。

> **已落地 ✅**：`TextBuffer`(UTF-8,`Native/TextBuffer.hpp`)与音频 PCM 边表(`Native/AudioRuntime.hpp`,即上表 `AudioStore`)均按本范式实现——调用方提供 arena + 槽表、运行时零内部分配、generation 守复用(决策 #16)。`PngStore` 的源字节由宿主持有、`PngDecodeRuntime` 消费(§9.1)。`KeyframeStore` / `GridTemplateStore` / `HandlerTable` 仍随各自特性延后。

> 注意：**id/class/name 不在此表**——它们在运行时就是裸数字（§2.2），不是变长数据、不进边表。
> 字符串↔数字的转换是上游编译器项目的事，与本库无关。

---

## 9. 建议的目录结构（放在 superproject，不动 Render2D submodule）

```
2D/
├─ Render2D/                      # submodule（只读，不改）
└─ ui/                            # 新库 Render2D::UI（依赖 Render2D::Render2D）
   ├─ CMakeLists.txt
   ├─ include/Render2D/UI/
   │  ├─ UI.hpp                   # 公共伞头（不得 include Native/SDL/解码后端）
   │  ├─ Component/               # 只有「核心没有」的 UI 输入组件;复用核心组件不在此重定义
   │  │  ├─ UiComponentTraits.hpp
   │  │  ├─ Hierarchy.hpp  Tag.hpp  BoxModel.hpp  Flex.hpp  Visual.hpp
   │  │  ├─ Animation.hpp  Typography.hpp  Media.hpp  Interaction.hpp
   │  ├─ Event/
   │  │  └─ Event.hpp             # UiEvent / DispatchedEvent（系统 I/O,非组件）
   │  ├─ System/                  # 直接读写核心组件,无 Bridge
   │  │  ├─ StyleResolveSystem.hpp  LayoutSystem.hpp  PaintSystem.hpp
   │  │  ├─ HitTestSystem.hpp  EventRouteSystem.hpp
   │  │  ├─ AnimationSystem.hpp  TransitionSystem.hpp
   │  └─ Native/                  # 解码/边表运行时（内部 target，伞头不暴露）
   │     ├─ TextBuffer.hpp  KeyframeStore.hpp
   │     ├─ PngDecodeRuntime.hpp  AudioRuntime.hpp   # Mp4DecodeRuntime 延后
   │     └─ HandlerTable.hpp
   └─ tests/                      # CTest: render2d.ui.<feature>；复用 Render2D 的 tests/support 薄 ECS
```

> 没有 `Bridge/` 目录,也没有 `Computed.hpp`/`Transform.hpp`(UI 版)——布局/绘制直接写核心
> `Transform`/`LocalBounds`/`Sprite`(§1.3、§7)。
> 与核心隔离纪律一致：解码后端（PNG/音频）像核心的 FreeType/SDL 一样，**只经内部 target 暴露，绝不从公共伞头 `UI.hpp` include**。

### 9.1 PNG 解码依赖：libpng + zlib（已定）

`PngDecodeRuntime` 后端用 **libpng + zlib**（成熟、高性能的工业标准；非测试脚手架级的 stb）。

- 按 Render2D 核心的 **三层依赖解析范式**接入（与 FreeType/HarfBuzz/SDL 同构）：
  ①复用宿主已定义的 target（`zlibstatic` / `ZLIB::ZLIB` / `png_static`）→ ② `add_subdirectory` 本地 checkout（submodule 即 pin）→ ③ FetchContent 不需要（submodule 已是 pin）。
- 作为 **git submodule** 钉版引入：`ui/third_party/zlib`（v1.3.1）、`ui/third_party/libpng`（v1.6.58）；`.gitmodules` 标 `ignore = dirty`（zlib 的 CMake 会就地改写源树的 `zconf.h`，属构建产物）。
- 编译为静态库，藏在内部 target `render2d_ui_png_runtime_support` 后，**绝不从公共伞头暴露**——和核心把 FreeType/SDL 锁在内部 target 的隔离纪律一致。落地细节：libpng 强制走自带的 `scripts/pnglibconf.h.prebuilt`（`PNG_LIBCONF_HEADER`，免 AWK/genout），并以 `ZLIB::ZLIB`→`zlibstatic` 别名 + 预置 `ZLIB_*` cache 变量满足 libpng 的 `find_package(ZLIB REQUIRED)`。
- 仅 `src/Native/PngDecodeRuntime.cpp` 这一个 TU include libpng 头（用 libpng 1.6 的**简化读 API** `png_image_*` → RGBA8，自动处理调色板/灰度/tRNS/16-bit）。
- **CPU 解码与 GPU 上传分两半,现已全部落地 ✅**：
  - `PngDecodeRuntime` 把 PNG 字节解成 **RGBA8 像素、写进调用方提供的缓冲**（运行时零分配,故不拖 McVector/MemoryCenter,保住 fast_math-only 的精简构建）。测试 `render2d.ui.png_decode` 解一张内嵌 2×2 RGBA PNG,验逐像素 + 错误路径。
  - ⚠ **设计更正(已据此实现)**：纹理填充**不走** `UploadCommand` / `VulkanUploadRingRuntime`——经核实那是**每帧 sprite 实例**上传到 GPU buffer 的设施,不是纹理。真正的纹理上传是核心 `VulkanResourceRuntime` 的 buffer→image 拷贝（`createBufferRef → writeBuffer → createImageRef → transitionImageLayout → recordCopyBufferToImage`,见核心 `tests/asset_scene_render_test.cpp`）,**需要活的 Vulkan device + MemoryCenter**。
  - GPU 半边 = `Native::UiImageUploadRuntime`(内部 target `render2d_ui_vulkan_support`),组合核心 `VulkanResourceRuntime`/`Command`/`Sync`/`Submit`：`uploadRgba8(像素,w,h)` 同步一次性 record→submit→waitFence,把 RGBA8 解码像素灌进一张 `TRANSFER_DST|SAMPLED|TRANSFER_SRC` 的采样 `VkImage`,返回核心 `ImageRef`;`fillReady` 据此填 `ImagePng.texture_id/generation` + `kImageReady`;**精简侧** `ImageBindSystem`(纯 span POD,无 Vulkan)再把 id+generation 盖到元素的核心 `Sprite` 上——这就是"下游 Sprite 凭 id+generation 失效刷新"的接缝。
  - 测试 `render2d.ui.image_upload`：CPU-always 部分验 `ImageBindSystem`(只盖 `kImageReady` 行,无设备也跑);GPU 部分(无设备则跳过,同核心 `vulkan_*` 的"无 GPU 即过"约定)解 2×2 PNG → 上传 → **回读逐字节等于解码像素** → `fillReady` → 绑到 `Sprite`,打通"解码→上传→ImagePng→Sprite"。在本机真实 GPU 上跑通(24 checks)。
  - **构建升级(单向门,已隔离)**：仅当 `RENDER2D_UI_BUILD_VULKAN_RUNTIME`(默认 ON)时 `add_subdirectory(../Render2D)`(强制核心 `TESTS/BENCHMARKS/FONT_RUNTIME/PRESENT_HOST/INSTALL` 全 OFF,只取 header-only `Render2D::Render2D` + MemoryCenter/fast_math/Vulkan),并产出内部 INTERFACE target `render2d_ui_vulkan_support`。精简的 `render2d_ui` 目标**原封不动**,11 个纯 POD 测试仍只挂 fast_math + 核心头、无需 Vulkan SDK;只有 `UiImageUploadRuntime` 及绑它的那一个测试见 Vulkan,**绝不从伞头 `UI.hpp` 暴露**——与单 TU libpng 同构的隔离。
> **本库不含 ECS**（§1.2）：上面没有 `World`/`Storage` 之类——实体存储由宿主（生产）或 Render2D `tests/support` 的薄 ECS（测试）提供。

---

## 10. 落地分批建议

**第一批（MVP，证明哲学跑通）—— 已完成 ✅**
- UI 输入组件:`Node` / `Hierarchy` / `ElementId` / `ClassList` / `Name` / `LayoutMode` / `BoxSize` / `Padding` / `Margin` / `Border` / `ZIndex` / `Background` / `Opacity` / `Visibility` / `Interactable` / `EventMask` / `InputState`
- 系统(直接读写核心组件):`LayoutSystem`(块布局→核心 `Transform`+`LocalBounds`) / `HitTestSystem`(读核心 `WorldBounds`) / `EventRouteSystem`(冒泡) / `PaintSystem`(→核心 `Sprite`) / `StyleResolveSystem`(**仅 #id / .class**)
- 测试(复用 Render2D `tests/support` 薄 ECS,全部 `-Werror` 通过):
  `render2d.ui.compile_smoke` / `event_bubbling` / `layout_block` / `style_resolve` / `paint_sprite`
- **未做(进第二批)**:`TextStyle`/`TextContent`/`ImagePng` 组件 + 文本/PNG 写核心 `Text`/`Sprite`、`Native::TextBuffer`/`PngDecodeRuntime`。

**第二批 —— 已完成 ✅**
- ✅ Flexbox:`FlexContainer`/`FlexItem` + `FlexLayoutSystem`(row/column、justify、align、grow)→ 核心 `Transform`+`LocalBounds`
- ✅ 文本:`TextStyle`/`TextContent` + `TextSystem` → 核心 `Text`(句柄式,UTF-8 缓冲延后)
- ✅ 动画:`Transition` + `AnimationSystem`(缓动、插值、完成清旗)
- ✅ 选择器扩展:伪类 `:hover/:active/:focus`(消费 `InputState`,`StyleResolveSystem` 已支持)
- ✅ `ImagePng` 组件 + `PngDecodeRuntime`(libpng+zlib submodule，**CPU 解码** → RGBA8，写入调用方缓冲)；测试 `render2d.ui.png_decode`(§9.1)
- ✅ `ImagePng` 的 **GPU 纹理上传**：`Native::UiImageUploadRuntime`(核心 `VulkanResourceRuntime` buffer→image) → 填 `ImagePng.texture_id/generation`+`kImageReady` → 精简 `ImageBindSystem` 盖到核心 `Sprite`;门控 `add_subdirectory(Render2D)` 接 Vulkan(§9.1)；测试 `render2d.ui.image_upload`(真实 GPU 回读逐字节验过)
- ✅ `BorderRadius`/`BoxShadow`/`Gradient` → SDF 材质(CPU + GPU 两半皆落地):**更正**——核心
  `SpriteMaterialBinding` 仅是绑定、不带参数,核心无 SDF 着色器、且只读,故 UI 自持参数块与管线。**CPU 半**:`Component/Material.hpp`
  (`BorderRadius`/`BoxShadow`/`Gradient` + 扁平 std430 `SdfMaterial` 参数块)+ `MaterialResolveSystem`(纯 span:圆角 CSS
  重叠钳制、%解析、特征旗标、无特征即 inactive 回退 Sprite);测试 `render2d.ui.sdf_material`(39 checks)。**GPU 半**:
  `ui/shaders/sdf.{vert,frag}`(圆角矩形 SDF + 边框环 + 投影 + 线性/径向渐变,IQ rounded-box)离线 `glslc` 编译→嵌入
  `Native/UiSdfShaders.hpp`;门控 `Native/UiSdfRenderRuntime`(组合核心 `Pipeline`/`Descriptor`/`Resource`/`Command`/`Sync`/`Submit`,
  **参数走存储缓冲**——核心 `VulkanPipelineRuntime` 无 push constant;全屏 quad 离屏画+回读);测试 `render2d.ui.sdf_render`
  (真实 GPU 渲染圆角矩形+渐变,回读验圆角剪掉、中心填充、渐变红→蓝)。门控隔离同 `UiImageUploadRuntime`,绝不入伞头。
- ✅ `Native::TextBuffer`、`AudioClip` + `AudioRuntime`(精简 CPU 边表,调用方存储、零内部分配,同 PNG 解码的精简哲学,绝不拖 McVector/MemoryCenter):**`Native/TextBuffer.hpp`** 是 `TextContent` 背后的 UTF-8 变长边表——单一 `buffer_id` 标识的连续 UTF-8 arena,`intern` 以 bump 方式追加并发 `(id+generation)` 句柄,`fillContent` 把槽位 `(buffer_id,offset,size,codepoint_count)` 盖进 `TextContent`(**1:1 映射核心 `Text` 的 utf8 字段**,`TextSystem` 直接转发字形流水线),generation 守槽位复用(释放-重用后旧句柄判 `StaleHandle`,同核心 `id+generation` 失效检测);测试 `render2d.ui.text_buffer`(63 checks)。**`Component/Media.hpp`** 补 `AudioClip` 组件(§2.9,Strict POD,入伞头)。**`Native/AudioRuntime.hpp`** 是 `AudioClip` 背后的 PCM 边表 + 播放运行时:`intern`/`resolve`/`fillClip`(填 `duration_s`)是同 TextBuffer 的句柄式边表;`advance`(纯状态机:推进 playhead、到时循环或停)+ `mix`(**确定性软件混音器**——已知 PCM 入、精确混音样本出:增益/逐样本求和/饱和钳制/playhead 偏移/循环/交错立体声),全程无设备即可验(同核心 `vulkan_*` 的"无 GPU 即过"约定,但这里**根本不碰设备**);无第三方编解码——宿主喂已解码 PCM(音频解码/解复用同 MP4 视频延后),同 TextBuffer 被喂已合法的 UTF-8;测试 `render2d.ui.audio_runtime`(75 checks)。两边表同 `PngDecodeRuntime` 隔离在 `Native/`、**绝不入伞头**,精简 fast_math-only 构建原封不动(已知简化:bump-only arena 释放不回收字节、混音假设各 clip 与输出同采样率/声道数无重采样)。
- ✅ 后代/子代组合选择器：`StyleResolveSystem` 增 `combinator`/`ancestor_*`(带默认成员初始化,旧规则构造免改) + 带 `parent_rows_`(父行索引,沿用 `LayoutSystem` 约定)的 `resolve` 重载,后代沿祖先链上溯、子代仅看直接父；特异性改 CSS 位值打包、内联自成层叠层;测试 `render2d.ui.combinator_selector`(17 checks)
- ✅ CSS `transform` 含 skew → 核心 `WorldTransform.affine`：`Transform2D` 组件(authored translate/scale/rotate/skew + transform-origin,inactive 即跳过免 zero-scale 退化) + `UiTransformSystem`(纯 span)把元素本地仿射 `T(O)·T(t)·R·K·S·T(-O)`(skew=CSS `skew()` 剪切,fast_math 无 helper 故内联) **后乘进核心 `WorldTransform.affine`**——世界摆位仍由核心 `TransformSystem`/布局负责,UI 只贡献本地 CSS 变换;测试 `render2d.ui.ui_transform`(35 checks)
- 新测试(全 `-Werror` 通过):`render2d.ui.flex_layout` / `text_system` / `transition` / `pseudo_class` / `combinator_selector` / `ui_transform` / `sdf_material` / `text_buffer` / `audio_runtime` / `png_decode` / `image_upload` / `sdf_render`

**端到端整合测试 —— 已完成 ✅(地基验收)**
- `render2d.ui.integration`(50 checks):在**一棵真实 3 层树**(扁平、按 depth 升序的行列)上**按序跑完整条流水线**,验证系统之间的**接缝**(单系统测试看不到的部分):
  `StyleResolve(#id/.class)` → `LayoutSystem`→核心 `Transform`+`LocalBounds` → 核心 `TransformSystem`→`WorldTransform` → 核心 `BoundsSystem`→`WorldBounds` → `HitTest`(命中最深的 label) → `EventRoute`(PointerDown 冒泡 label→button→root) → 沿命中路径置 `:hover` → **`StyleResolve` 再跑(交互闭环合上,`.btn:hover` 胜出)** → `PaintSystem`→核心 `Sprite`(button 变色、header opacity 折进 alpha) → `TextSystem`→核心 `Text`。
- ✅ `render2d.ui.ecs_integration`(42 checks):把**同一条流水线的核心产出**(`Transform`/`LocalBounds`/`Sprite`/`Text`)**散射进核心 `tests/support/MiniEcs`**(代世实体表),再用核心自带的 `gatherRenderInputs` 稀疏→稠密 gather 喂核心 `TransformSystem`/`BoundsSystem`,**按实体句柄回读**验证(CSS 颜色落到某实体的 `Sprite`);并验扁平数组做不到的**代世生命周期**——销毁节点后它自动从 gather 出的渲染集消失、旧句柄读回 null、空槽以 +1 generation 回收。门控同 `image_upload`(`MiniEcs` 头部即 `RenderVector.hpp`,依赖 `MemoryCenter`;本测试 CPU-only,无设备)。
- **关键约束记录**:`integration` 用扁平 `std::array` 行列(本就等于 `gatherRenderInputs` 的稠密列输出),刻意**不引** `MiniEcs`——后者头部即 `#include RenderVector.hpp`,会把 `MemoryCenter`+`Vector_New` 拖进 UI 的精简构建(只挂 `fast_math`)。GPU 上传阶段(门控 `RENDER2D_UI_BUILD_VULKAN_RUNTIME`)把 `MemoryCenter` 引入构建后,`ecs_integration` 即补上"走真实 ECS"的那一半(挂该 vulkan 门控目标);UI 库**不自造 ECS**,直接复用核心 `MiniEcs`(§1.2)。稀疏 ECS→稠密列的 gather 亦由核心 `render2d.mini_ecs_pipeline` 覆盖。

**第三批 —— 进行中**
- **`VideoMp4` + 视频流水线（MP4 视频）** —— 按"**系统 = ECS 阶段(动词,纯 POD span→span)、Native 运行时 = 它驱动的资源(设备 + 变长态)**"分阶段落地(同 PNG 的解码/上传两段式、`AudioRuntime` 的"自持播放、延后编解码"):
  - ✅ **阶段 1：编解码无关的播放骨架**。`Component/Media.hpp` 补 `VideoMp4` 组件(= `ImagePng`(每帧纹理句柄) ∪ `AudioClip`(playhead/时钟),Strict POD,入伞头) + `kVideo{Stopped,Playing,Paused}`/`kVideo{Unloaded,Loading,Ready,Failed}`。`System/VideoClockSystem.hpp`(纯 span POD,**无设备、确定性**)即"调度 = 组件 + 系统":`advance(dt)` 自由运行时钟(推进 playhead、到时 `loop`/`stop`)、`sync(master_times)` 锁定主时钟(playhead 追**音频主时钟**——音频卡顿比丢帧更刺耳,故音轨为主),两者皆 `current_frame = floor(pos·fps)`,帧号前跳 >1 即隐式**丢帧**、不变即**重复**,`write_count` = 需重传的视频数(同 `ImageBindSystem` 语义)。测试 `render2d.ui.video_clock`(55 checks)。
  - ✅ **阶段 2：解复用 + 解码系统**。`Native/Mp4Demux.hpp`(**手写 ISO-BMFF 解析,零第三方依赖、CPU、调用方输出数组、零内部分配**):两段式 `readInfo`(走 moov/trak/mdia/.../stbl 取首个视频轨的 codec/宽高/timescale/duration/sample_count + avcC/hvcC 配置字节范围)+ `extractSamples`(`stsc×stsz×stco×stts×ctts×stss` **扁平化**为每帧 `{offset,size,is_sync,dts,pts}`,单趟、全程边界校验);`VideoDemuxSystem`(纯 POD)把 `VideoSourceInfo`(经 `Mp4Demux::timing` 算秒/帧率)盖到 `kVideoLoading` 行→`kVideoReady`/`Failed`。`Native/Mp4DecodeRuntime.hpp`:**解码帧环**——generation 守的句柄、环命中去重、最旧逐出、调用方像素 arena/槽表(零内部分配,同 `AudioRuntime`);**编解码接缝**=确定性合成 YUV420(`synthesizeYuv420`),真 H.264/H.265(Vulkan Video 硬解最优 / 软解回退)是**唯一**的替换点,环/句柄/上层系统逐字节不变(同 `AudioRuntime`"自持帧管理、延后编解码")。`VideoDecodeSystem`(纯 POD)产出每帧解码工作单(每个 ready 非 stopped 行一条 `VideoDecodeRequest` 带时钟选的 `current_frame`),同核心 command-build 系统。测试 `render2d.ui.mp4_demux`、`render2d.ui.video_decode`。
  - ✅ **阶段 3:色彩转换 + GPU 上传系统**。`System/VideoColorConvertSystem.hpp`(纯 POD,**无设备、确定性**):平面 YUV420→紧致 RGBA8(ITU-R BT.601 限幅,最近邻色度),按手算黑/白/纯红逐像素验。**复用最大化的取舍**:色彩转换落 CPU(而非上传期 GPU 着色器)后,产出的 RGBA8 **原样喂既有 `UiImageUploadRuntime`**(RGBA8→采样 `VkImage`,新增 `fillReadyVideo` 盖 `VideoMp4` 纹理句柄)与 `VideoBindSystem`(纯 POD,**结构同 `ImageBindSystem`**,因源组件类型不同而独立)——视频因此**零新增 Vulkan/SPIR-V**;GPU YUV→RGB 着色器是已记录的后续优化。测试 `render2d.ui.video_upload`(门控,真实 GPU 上把合成帧 YUV→RGBA8 上传+回读逐字节验过)。**已知简化(记为后续)**:每帧新建 `VkImage`(纹理环复用待做)、BT.601 限幅/最近邻色度(BT.709/全幅/双线性待做)、合成解码器(真 codec 待门控引入)。
- ✅ **Grid（显式轨道网格）** —— 决策 #19：`GridContainer`（句柄 + 默认对齐）/`GridItem`（0 基轨道索引 + span / `kGridAuto` 全自动）组件 + `Native/GridTemplateStore`（§8 句柄边表：调用方轨道 arena + 槽表、零内部分配、generation 守复用）+ `GridLayoutSystem`（纯 span：显式放置校验 → 行向自动流（可溢出为隐式 Auto 行）→ Px/Auto(内容最大)/Fr(剩余按权重) 轨道求解 → 逐轴对齐写核心 `Transform`+`LocalBounds`；scratch 全由调用方提供，隐式行上界 = 模板行数 + 子项数）。首版边界（同 Flex 批 2 的记法）：无 minmax()/repeat()/命名线/区域、无 dense 回填、部分显式按全自动、多跨项不参与 Auto 内容尺寸、负剩余不收缩。测试 `render2d.ui.grid_template_store` / `grid_layout`。
- ✅ **盒模型补全：百分比尺寸 + min/max 约束** —— 决策 #20：`kSizePercent` 在块布局（父内容宽/确定高度链）与 Flex（容器主/交叉轴）正式消费，`min_w/min_h/max_w/max_h` 经共享 `clampBoxExtent` 全模式钳制（Flex 含 grow 后钳制，无 freeze-再分配）。测试 `render2d.ui.layout_sizing` / `flex_sizing`。
- ✅ **Flex wrap + shrink** —— 决策 #21：贪心折行（行高=行内最大交叉、`gap_cross` 行距、逐行 justify/grow），负剩余按 CSS scaled shrink factor（shrink×base）加权收缩并钳 min/max。测试 `render2d.ui.flex_wrap`。
- ✅ **SDF 虚线/点线边框** —— 决策 #22：`Border.dash_len` + `SdfMaterial` 第 0 行 reserved 槽改作 `border_style/dash_len`（参数块仍 128B），着色器按圆角矩形周长弧长生成 dash/dot 图案并取整拟合周期，GPU 像素回读验证。测试 `render2d.ui.sdf_material` / `sdf_render` 扩展。
- ✅ **position: relative / absolute / fixed** —— 决策 #23：`Offset` 组件（四边 + `kEdge*` 掩码）+ `LayoutSystem` 脱流定位（absolute 对父 padding 盒、fixed 对 viewport；不计父高、不推进堆叠、双边拉伸、relative 偏移不动兄弟）。sticky 继续 deferred。测试 `render2d.ui.position`。
- ✅ **Grid minmax() + repeat()** —— 决策 #24：轨道 `size_min/size_max` 在求解后统一钳制（无 freeze-再分配）；`GridTemplateStore::internRepeat` 在 intern 时把 repeat(N, pattern) 展开为平铺轨道。命名线/区域仍属上游编译器（决策 #7）。测试 `render2d.ui.grid_template_store` / `grid_layout` 扩展。
- ✅ **多行文本排版** —— 决策 #25：`TextLayoutSystem`（纯 span，自带 UTF-8 解码）+ `FontMetricsView`（宿主字体运行时→纯系统的度量接缝）：贪心折行（空格断点带行尾悬挂修剪 + CJK 逐字 + `\n`）、white-space（normal/nowrap/pre）、left/center/right 对齐、行高解析链。测试 `render2d.ui.text_layout`。
- ✅ **inline / inline-block 流式布局** —— 决策 #26：`InlineLayoutSystem`（原子盒贪心折行 + vertical-align baseline/top/middle/bottom）+ `LayoutSystem` 消费 `display`（inline 行退出块堆叠）+ `content_heights_` 跨度（外部测量高喂 auto 高，宿主二遍流程）。测试 `render2d.ui.inline_layout`。
- ✅ **alpha 混合** —— 决策 #27：`PaintOrderSystem`（堆叠序 DFS + 透明度乘积下传）+ `PaintSystem::runOrdered`（按 paint order 出 sprite、可选预乘）+ PNG 解码预乘选项 + `UiBlendRenderRuntime`（UI 自持预乘混合管线，核心 blend 硬编码关且只读；真实 GPU 回读验证画家序 source-over）。测试 `render2d.ui.paint_order` / `alpha_blend`。
- ✅ **overflow 裁剪 + 滚动容器** —— 决策 #28：`ClipRectSystem`（祖先 overflow 逐轴相交求每行世界裁剪矩形，1:1 映射 VkRect2D scissor）+ `ScrollShiftSystem`（子树并集求可滚动余量并钳制 ScrollOffset、按 -offset 平移后代、嵌套滚动容器累加）+ `UiBlendRenderRuntime::renderQuadsClipped`（逐 quad scissor，GPU 回读验证裁掉即消失）。测试 `render2d.ui.clip_rect` / `clip_render`。
- ✅ **命中测试消费裁剪矩形** —— 决策 #29：`HitTestSystem::hitTest` 增 `clip_rects_` 跨度（空 = 旧行为），候选行须同时含点于其世界盒与裁剪矩形——被祖先 overflow 裁掉的区域不再可点，与 scissor 绘制的可见性严格一致。测试 `render2d.ui.clip_rect` 扩展。
- ✅ **块流正确性包：border 参与布局 + box-sizing + margin collapsing** —— 决策 #30：`LocalBounds` 正式为**边框盒**，`borders_` 跨度（空 = 零边框）+ `box_sizing` 消费（content-box 下 px/percent 设内容、border-box 设边框盒，min/max 在属性域钳制）；垂直 margin 折叠（兄弟链、穿透空盒、父-首/末子带 border/padding/BFC/auto 高守卫）；absolute 包含块升级为真 padding 盒；scratch 1n→6n。测试 `render2d.ui.block_flow`。
- ✅ **固有尺寸：min/max-content + shrink-to-fit + aspect-ratio** —— 决策 #31：`kSizeMinContent/kSizeMaxContent` 宽度关键字 + `IntrinsicSize` 宿主测量跨度（由 `TextMetrics.min_content_width` / 无折行 `max_line_width` 等喂入，负值 = 无测量、从在流子级推导）+ `LayoutSystem` 新增 **Pass 0**（自底向上求每行 min/max-content 内容宽，复用 eff_top/eff_bot 槽，scratch 仍 6n 零分配）；关键字按 CSS Box 3 §11 **不受 box-sizing 影响**（恒设内容盒、边框盒随之增长）；脱流 auto 宽（非双边锚定）与 inline-block auto 宽更正为 **shrink-to-fit**（CSS 2.1 §10.3.7/10.3.9）；`aspect_ratios_` 跨度把确定宽转成**首选** auto 高（内容更高仍胜出，border-box 作用于边框盒）；`TextLayoutSystem` 产出 `min_content_width`（最长不可断段，带断点快照回滚防折行重walk重复计数）。已知简化：percent 宽行 Pass 0 按 auto 推导、inline 行不作贡献（由宿主测量承载）、flex/grid 不消费关键字（随批次④⑤）。测试 `render2d.ui.intrinsic_sizing`。
- ✅ **position: sticky** —— 决策 #32：`StickySystem`（纯 span，scratch 3n，原地平移）：LayoutSystem 把 sticky 与 static 同构地在流布局；ScrollShiftSystem 先钳偏移并平移（sticky 位移因此**不影响可滚余量**）；StickySystem 复算逐行累计平移还原未平移坐标，在内容域求约束位移（最近可滚祖先 padding 盒 scrollport + top/bottom/left/right 阈值、top/left 优先），按包含块（父内容盒）钳制——父级滚过即随内容滚走绝不逃逸；fixed 祖先断链回退 viewport；阈值零滚动时也生效（CSS 最小满足位移）；stuck 行整棵子树随行、嵌套 sticky 可组合；只消费块级 sticky（inline/flex/grid 项随其系统批次）。测试 `render2d.ui.sticky`。
- ✅ **Flex 规范细节** —— 决策 #33：`FlexLayoutSystem` 重写（签名 6→12 参，scratch 5n）：盒模型全量消费（padding/border 进边框盒、margin 参与剩余空间——flex 不折叠、box-sizing 定 base/min/max 域）；grow/shrink 改 **CSS freeze-再分配**循环（钳制即冻结、余量重分至稳定，Σgrow<1 只分该比例）；`FlexContainer.align_content` 尾字段（追加式）消费 stretch/start/center/end/space-between；首基线对齐（`kAlignBaseline` + 宿主 `baselines_` 跨度，row 向、margin 不参与基线数学为记明简化）。测试 `render2d.ui.flex_spec`。
- ✅ **Grid 补全** —— 决策 #34：`GridLayoutSystem` 补全（签名 11→16 参，末尾可选 `ResolvedTracks*`）：`auto-flow: column`（含列向隐式 Auto 列）、`kGridAutoFlowDense` 密排回填（行/列双轴）、半显式单轴锁定放置、多跨项 Auto 轨道赤字按升序 span 均摊（CSS Grid §12.4-12.5 首版）、每项盒模型可选跨度（padding/margin/border/box-sizing 消费，内容贡献取 outer margin-box，stretch 扣 margin 并在属性域钳制）、subgrid 接缝（`ResolvedTracks` + `sliceSubgridTracks` 零分配切出父轨道作子网格固定列/行模板）。测试 `render2d.ui.grid_spec`。
- ✅ **完整 Inline Formatting Context（IFC）** —— 决策 #35：`IfcLayoutSystem`（纯 span 零分配，入伞头）与共享 POD 接缝（`IfcItem`/`IfcContainer`/`IfcFragment`/`IfcLineBox`/`IfcMetrics`）：混合 UTF-8 文本、原子行内盒（图标/inline-block）与非替换行内盒（`<span>` 的 padding/border/margin，最多 16 层嵌套）的跨项碎行排版；`box-decoration-break:slice`（左边缘仅首片、右边缘仅末片、首词即换行时不留空残桩、垂直 padding/border 不撑高行盒）；CSS 2.1 §10.8.1 strut 行高与半行距模型 + 基线/顶/中/底垂直对齐；同行连续文本片合并与行尾空格修剪。测试 `render2d.ui.ifc_layout`。
- ✅ **断行规则完整化 + 字体塑形/匹配接缝** —— 决策 #36：`AdvancedTextLayoutSystem` + `FontMatchSystem`（纯 span 零分配，入伞头）及 `Typography.hpp` 共享 POD（`KerningPair`/`ShapedGlyph`/`FontFaceDescriptor`/`TextLayoutOptions`/`AdvancedTextLine`）：UAX #14 核心规则（GL 非断行胶水 NBSP/WJ、LB13 行首禁则 CL/CP/EX/IS/NS、LB14 行尾禁则 OP、LB21 连字符断后且保护负数、CJK ID）、`word-break`（Normal/BreakAll/KeepAll）、`hyphens:manual`（U+00AD 软连字符零宽/断行加 `-` 宽置 `kTextLineFlagHyphenated`）、`text-overflow:ellipsis`（NoWrap 单行与 `max_lines` 多行截断置 `kTextLineFlagEllipsized`）、码点路径字距对（kerning）与 HarfBuzz 级预塑形字形串按 cluster 边界折行（保连字、多字体回退）、CSS Fonts 4 §5.2 字重/样式与字体回退链匹配。测试 `render2d.ui.text_shaping_layout`。
- ✅ **float + clear + BFC** —— 决策 #37：`Component/Float.hpp`（`FloatStyle` 注册组件 + `FloatExclusion`/`FloatBand` 共享 POD）与 `FloatLayoutSystem`（纯 span 零分配，入伞头）：左右浮动放置与带宽不足逐段下沉（含 CSS 2.1 §9.5.1 规则 5 顶边单调）、`clear: left/right/both`（对在流块与后续浮动均生效）、BFC 避让（`kBfcRoot` / `overflow!=visible` / `inline-block` 自动宽收缩、定宽下沉）与容器 BFC 包裹浮动（CSS 2.1 §10.6.7）、`availableBandAt` 供行盒查询浮动旁可用带宽。测试 `render2d.ui.float_bfc`。
- ✅ **table + multi-column + writing-mode** —— 决策 #38：`Component/TableMultiCol.hpp`（`TableContainer`/`TableCell`/`MultiColContainer`/`WritingModeStyle` 注册组件 + `TableResolved`/`MultiColResolved`/`LogicalRect` 共享 POD）与 `System/TableMultiColSystem.hpp`（纯 span 零分配，入伞头）：CSS 2.1 §17.5.2 自动/固定列宽表格布局（含 `colspan`/`rowspan` 升序赤字分配、`border-spacing`/`border-collapse`）；CSS Multi-column 列数/列宽求解、自动均衡与定高分栏、`column-span:all`；CSS Writing Modes 4 逻辑→物理坐标映射（`horizontal-tb` LTR/RTL、`vertical-rl`、`vertical-lr`）。测试 `render2d.ui.table_multicol_writing`。
- ✅ **滚动与工程化（滚动条/scroll-snap/平滑滚动/滚动虚拟化/增量布局）** —— 决策 #39：`Component/Clip.hpp` 扩充注册组件（`ScrollbarStyle`/`SmoothScrollState`/`ScrollSnapConfig`/`LayoutDirty`）与共享 POD（`ScrollbarMetrics`/`ScrollSnapItem`/`VirtualWindow`/`LayoutCacheEntry`），新增 `System/ScrollEngineeringSystem.hpp`（纯 span 零分配，入伞头）：`ScrollbarSystem`（纵横轨道/滑块几何、`min_thumb_length`/`auto_hide`、拖动逆映射）、`ScrollSnapSystem`（mandatory/proximity、start/center/end、`scroll-padding`）、`SmoothScrollSystem`（临界阻尼弹簧与指数平滑收敛）、`VirtualScrollSystem`（等高 O(1) 与变高前缀和 O(log N) 可见窗口 + overscan）、`IncrementalLayoutSystem`（输入哈希与约束变化检测、自底向上 `kDirtySubtree` 传播、自顶向下选择性 `kDirtyRelayout` 跳过干净子树与提交递增代次）。测试 `render2d.ui.scroll_engineering`。
- ✅ **FreeType + HarfBuzz + SheenBidi 真实字体塑形运行时接入（复用 Render2D 核心）** —— 决策 #40：新增 `RENDER2D_UI_BUILD_FONT_RUNTIME`（默认 ON，自动检测 `../Render2D/third_party/{freetype,harfbuzz,sheenbidi}` 存在时开启核心 `RENDER2D_BUILD_FONT_RUNTIME=ON` 并导出隔离目标 `render2d_ui_font_support` / `Render2D::UI::FontSupport`，零重复引入子模块、绝不入伞头、lean 零影响）与 `Native/UiFontShapeRuntime.hpp`（直接组合核心 `Render2D::FontShapeRuntime` + `BidiItemizeRuntime` + `Utf8DecodeSystem`：加载真实 TTF/OTF 填充 `FontMetricsView`、经 SheenBidi+HarfBuzz 塑形转出带 UTF-8 字节 cluster 的 `UI::ShapedGlyph` 喂入 `AdvancedTextLayoutSystem::layoutShaped`、按 `FontMatchSystem` 字体回退链分段塑形、直通核心 `rasterizeGlyph`）。测试 `render2d.ui.font_shape_runtime`（无系统 TTF 时优雅跳过，有字体时真实跑通）。
- `Filter`/`ClipPath`、富文本、可达性(name/role)。

---

## 11. 决策记录

**已拍板（2026-06-20）**
1. ✅ UI 组件**保留 `<Provider, Dim>` 模板**，贯穿到底（§1.1）。
2. ✅ 本库**不含 ECS、不管生命周期**；生产用宿主 ECS，测试复用 Render2D `tests/support` 薄 ECS（§1.2）。
3. ✅ 第一批选择器**仅 `#id` 与 `.class`**（§5）。
4. ✅ MP4 视频**延后**到第三批；第一批多媒体为 Text / PNG（音频运行时进第二批）（§2.9、§10）。
5. ✅ `ClassList` **固定 8 个、无溢出路径**，`count > 8` 直接报错（§2.2）。
6. ✅ PNG 解码用 **libpng + zlib**（成熟高性能，按核心三层依赖范式以 submodule 引入），不用 stb（§9.1）。
7. ✅ **id/class/name 在本库即裸数字 `U32`**；字符串↔数字转换是上游编译器项目的职责，本库与测试只用数字，
   **不含 `StringInternTable`、不做任何字符串处理**（§2.2、§8）。
8. ✅ **直接复用核心渲染组件,无 Bridge**:UI 系统就地读写核心 `Transform`/`LocalBounds`/`Sprite`/`Text`/`WorldTransform`;
   删除 `ComputedLayout`/`UiTransform`/`UiToCoreLowering`(§1.3、§7)。
9. ✅ **一元素→多图元(1:N) 走方案 A**:单 `Sprite` + `SpriteMaterialBinding` 材质参数(SDF),非子实体、非 Bridge（§1.3）。

**补充（2026-06-21）**
10. ✅ **PNG 分两半落地，且更正上传环前提**：本批只做 **CPU 解码**(`PngDecodeRuntime`，libpng 1.6 简化读 API → RGBA8 写入调用方缓冲，零内部分配、不拖 MemoryCenter)；**GPU 纹理上传延后**。经核实，纹理填充**不经** `UploadCommand`/`VulkanUploadRingRuntime`(那是每帧 sprite 实例上传)，而是核心 `VulkanResourceRuntime` 的 buffer→image 拷贝(需 Vulkan)——§9.1 已更正。libpng 走 `pnglibconf.h.prebuilt`(免 AWK) + `ZLIB::ZLIB`→`zlibstatic` 别名满足其 `find_package(ZLIB)`（§9.1）。
11. ✅ **PNG GPU 上传半边落地 + UI 接 Vulkan(门控、单向门)**：`Native::UiImageUploadRuntime` 组合核心 `VulkanResourceRuntime`/`Command`/`Sync`/`Submit`,同步一次性把 RGBA8 解码像素上传到采样 `VkImage`,`fillReady` 填 `ImagePng`,精简 `ImageBindSystem`(纯 span POD)把 id+generation 盖到核心 `Sprite`。构建经 `RENDER2D_UI_BUILD_VULKAN_RUNTIME`(默认 ON)`add_subdirectory(../Render2D)` 引入 MemoryCenter+Vulkan(核心 `TESTS/BENCHMARKS/FONT/PRESENT/INSTALL` 全 OFF);精简 `render2d_ui` 与既有 11 个纯 POD 测试**原封不动、无需 Vulkan SDK**,Vulkan 只经内部 target `render2d_ui_vulkan_support` 暴露、**绝不入伞头 `UI.hpp`**(同单 TU libpng 的隔离)。测试 `render2d.ui.image_upload` 在本机真实 GPU 上**回读逐字节验过**(§9.1、§10)。
12. ✅ **MiniEcs 宿主级整合测试落地**：`render2d.ui.ecs_integration`(42 checks)把流水线核心产出(`Transform`/`LocalBounds`/`Sprite`/`Text`)散射进核心 `tests/support/MiniEcs`、用核心 `gatherRenderInputs` 稀疏→稠密 gather 喂核心 `TransformSystem`/`BoundsSystem`、**按实体句柄回读**,并验**代世生命周期**(销毁→渲染集自动剔除、旧句柄读回 null、空槽 +1 generation 回收)。**复用核心薄 ECS,不在 UI 库另造一套**(§1.2);UI 组件是 `SupportedUiComponent` 而非核心 `SupportedRenderComponent`,故**不入** `MiniEcs`——只有流水线**产出的核心渲染组件**经它往返,这正是宿主 ECS 实际持有的可渲染集。门控同 `image_upload`(经 `render2d_ui_vulkan_support` 链入 `MemoryCenter`;测试本身 CPU-only)。即决策 #11 中"现已可做"的那个后续补充项的兑现(§10、§1.2)。

13. ✅ **后代/子代组合选择器落地**：`StyleResolveSystem` 的 `StyleRule` 增 `combinator`(None/Descendant/Child)+`ancestor_kind`/`ancestor_value`(带默认成员初始化,故旧规则的指派初始化免改、且豁免 `-Werror` 的缺字段告警);新增带 `parent_rows_`(父行索引,`kNoRow` 为根,沿用 `LayoutSystem`/`EventRouteSystem` 约定)的 `resolve` 重载——后代沿祖先链上溯、子代只看直接父。特异性由扁平标量改为 **CSS `(id,class,type)` 位值打包**并按复合**相加**(`.menu .item` > 裸 `.item`);层叠分层为 **`!important` > 内联 > 特异性 > 源序**(内联自成一层,修了旧扁平模型下高特异性复合越过实体内联值的隐患)。无层级时(简单 `resolve` 重载)组合选择器自动失效。测试 `render2d.ui.combinator_selector`(17 checks)验后代达孙、子代仅直接、非后代排除、特异性相加胜裸类、等特异性按源序、无层级失效、错长 `parent_rows_` 拒绝;既有 4 个选择器/整合测试经特异性重排后仍全绿。CSS `transform` skew→`WorldTransform.affine` 见决策 #14。

14. ✅ **CSS `transform`（含 skew）→ 核心 `WorldTransform.affine` 落地**：核心 `Render2D::Transform` 是 TRS（平移/旋转/缩放），**无法表达剪切**,故 CSS `skew()` 没有 TRS 形——必须写全仿射。新增 `Component/Transform2D.hpp`(authored CSS 变换输入:translate/scale/rotate/skew + transform-origin 本地像素 + `flags`;**非** §1.3 删除的 `UiTransform` 桥接型,而是同 `Background`/`Opacity` 的样式输入)与 `System/UiTransformSystem.hpp`(纯 span)。系统按行组本地仿射 `T(O)·T(t)·R·K·S·T(-O)`(固定 translate→rotate→skew→scale 顺序,作者序列的扁平化;skew=CSS `skew(ax,ay)` 剪切矩阵 `[[1,tanax,0],[tanay,1,0],[0,0,1]]`,fast_math 无 helper 故内联),再 **`mat3MultiplyAffine` 后乘进核心 `WorldTransform.affine`**(核心 `TransformSystem` 已由布局产出的那个),`source_id` 保留、仅改 `affine`。**世界摆位留在核心,UI 只贡献本地 CSS 变换**(就地,§2.6、§5)。`kTransform2DActive` 未置位的行(含 zero-init)跳过——避免 `scale=0` 退化成零矩阵。两头文件入伞头 `UI.hpp`(纯 POD,精简构建可见)。测试 `render2d.ui.ui_transform`(35 checks)以手算矩阵验:translate/scale/rotate/skew 各自绕原点正确、剪切经仿射往返(本路径的存在理由)、CSS 变换后乘到布局世界平移上、transform-origin 的不动点不动(绕中心旋转/缩放)、inactive 即 no-op、`source_id` 保留与 read/write 计数、错长 world span 拒绝。全 15 个 ctest 绿(`-Werror`)。

15. ✅ **SDF 材质——更正前提 + CPU/GPU 两半落地**：调查核心后**更正设计前提**:`SpriteMaterialBinding` 只是*绑定*(`material_id`/`pipeline_id`/`sampler_index`),**不携带任何材质参数**;核心**无** SDF/圆角/阴影/渐变着色器(仅测试用 `kGradientFragSpv`),`VulkanSpriteMaterialParams{tint,blend}` 是无着色器消费的 CPU 占位;且 Render2D **只读**。故"塞进 `SpriteMaterialBinding`"不成立——改由 **UI 库自持参数块与门控管线**(同 PNG 的两段式)。**CPU 半 ✅**:`Component/Material.hpp` 新增 `BorderRadius`/`BoxShadow`/`Gradient`(按 §2.5,渐变定长 4 色标)与 `SdfMaterial`——后者是**扁平 std430 参数块**(8×16 字节行、纯标量,1:1 映射着色器存储缓冲结构)。`System/MaterialResolveSystem.hpp`(纯 span)读 `Background`/`Border`/`BorderRadius`/`BoxShadow`/`Gradient`+核心 `LocalBounds`,做几何相关的 CPU 活:**CSS 圆角重叠钳制**(相邻角半径不得超过边长)、`%`解析(min(w,h))、特征旗标、无特征即 inactive(回退 Sprite)。测试 `render2d.ui.sdf_material`(39 checks)。**GPU 半 ✅**:`ui/shaders/sdf.{vert,frag}`(IQ 圆角矩形 SDF + 边框环 + 投影 + 线性/径向渐变,片元单遍合成,std430 存储缓冲结构 1:1 镜像 `SdfMaterial`)经离线 `glslc`(SDK 1.3.296)编译→`Native/UiSdfShaders.hpp` 嵌入 `constexpr U32[]`(无在构着色器编译器,同核心约定);门控 `Native/UiSdfRenderRuntime` 组合核心 `Pipeline`/`Descriptor`/`Resource`/`Command`/`Sync`/`Submit`,全屏 quad 离屏画+回读——**参数走存储缓冲 binding 1**(核心 `VulkanPipelineRuntime` 无 push constant;混合关故片元内合成、清成透明)。测试 `render2d.ui.sdf_render` 在真实 GPU 渲染圆角矩形+渐变,回读验圆角剪掉(透明)、中心填充、渐变红→蓝。两 CPU 头文件入伞头(纯 POD,精简构建可见);着色器/GPU 头文件同 `UiImageUploadRuntime` 隔离在 `render2d_ui_vulkan_support`、绝不入伞头。已知简化(记为后续):边框单宽度(取四边最大)、内阴影/锥形渐变近似、单元素全屏 quad(多元素实例化批处理待做)。

16. ✅ **`Native::TextBuffer` + `AudioClip`/`AudioRuntime` 落地——变长资源的"句柄 + Native 边表"通用范式(§8)兑现,第二批收尾**：两者都是**精简 CPU 边表**——调用方提供 arena + 槽表,运行时**零内部分配**,故同 `PngDecodeRuntime` 只挂 fast_math、不拖 McVector/MemoryCenter,也同所有 Native 运行时**绝不入伞头 `UI.hpp`**(只 `AudioClip` 组件入伞头)。**`Native/TextBuffer.hpp`**:`TextContent` 背后的 UTF-8 变长边表,单一 `buffer_id` 标识连续 arena,`intern` bump 追加发 `(id+generation)` 句柄,`fillContent` 盖 `(buffer_id,offset,size,codepoint_count)` 进 `TextContent`——**1:1 映射核心 `Text` 的 utf8 字段**,`TextSystem` 原样转发字形流水线;`resolve`/`release` 经 generation 守槽位复用(释放-重用后旧句柄 `StaleHandle`)。**`Native/AudioRuntime.hpp`**:`AudioClip` 背后的交错 I16 PCM 边表 + **播放运行时**——`intern`/`resolve`/`fillClip`(填 `duration_s`) 同句柄式边表;`advance` 是纯状态机(推进 playhead、到时 `loop_flag` 循环或停),`mix` 是**确定性软件混音器**(已知 PCM 入、精确样本出:增益/逐样本求和/饱和钳制/playhead 偏移/循环/交错立体声),全程**不碰设备**即可逐样本回验。无第三方音频编解码:宿主喂已解码 PCM(解码/解复用同 MP4 视频延后),恰如 TextBuffer 被喂已合法 UTF-8、唯 PNG 因 libpng 已钉版而真解码。已知简化(记为后续):bump-only arena `release` 不回收字节(`reset` 整体回收)、混音假设各 clip 与输出同采样率/声道数(无重采样/声道转换)。测试 `render2d.ui.text_buffer`(63 checks)、`render2d.ui.audio_runtime`(75 checks),全 `-Werror` 通过;第二批 ⬜ 清零、整批 ✅。

**补充（2026-06-27）**
17. ✅ **视频流水线——架构定调 + 阶段 1(播放骨架)落地**。按用户定调:**每一段都做成系统**(demux / decode / 调度 / 色彩转换 / GPU 上传 / 纹理渲染),高性能、现代化、ECS,**分阶段**交付。统一范式:**System = ECS 阶段(动词,纯 POD span→span)、Native 运行时 = 它驱动的资源(设备 + 变长态)**——二者组合,正是图像路径已有的 `ImageBindSystem`(纯 POD)+ `UiImageUploadRuntime`(门控 Vulkan)。六阶段映射:`VideoDemuxSystem`→`Mp4Demux`、`VideoDecodeSystem`→`Mp4DecodeRuntime`(门控)、**`VideoClockSystem`→无(纯算术)**、`VideoColorConvertSystem`/`VideoUploadSystem`→`UiVideoUploadRuntime`(门控)、`ImageBindSystem`(**原样复用**)→核心 `Sprite`。**阶段 1**(本次):`VideoMp4` 组件(= `ImagePng` ∪ `AudioClip`) + `VideoClockSystem`——**编解码无关、无设备、确定性**的 A/V 调度(自由运行 `advance` / 锁主时钟 `sync`、`time→frame`、丢帧/重复/循环/停),恰如 `AudioRuntime` 自持播放而延后编解码;已落地的 `AudioRuntime` 正是视频的**主时钟**,投资回报兑现。测试 `render2d.ui.video_clock`(55 checks),全 `-Werror` 通过;全 20 个 ctest 绿。阶段 2(demux + decode 门控接缝、解码帧环)、阶段 3(YUV→RGB 纹理环上传)待做(§10)。

18. ✅ **视频流水线——阶段 2/3 落地,六阶段全通**。承 #17 定调,把余下五段全部做成系统并接通端到端,**自选最优方案**落实"完善、高性能、ECS、分阶段":
    - **demux**:`Mp4Demux` **手写 ISO-BMFF**(零第三方依赖——容器解析够简单,故同 `TextBuffer`/`AudioRuntime` 一样 CPU-only、调用方输出数组、零内部分配,不拖 McVector/MemoryCenter、不入伞头),`readInfo`+`extractSamples` 两段式扁平化样本表,全程边界校验(越界框→读作缺失→`NotMp4`,表内计数超界→`MalformedBox`)。`VideoDemuxSystem`(纯 POD)经 umbrella 安全的 `VideoSourceInfo` 接缝盖 `VideoMp4` 行(`kVideoLoading`→`Ready`/`Failed`),不碰字节。
    - **decode**:`Mp4DecodeRuntime` 是**解码帧环**(generation 句柄/环命中去重/最旧逐出/调用方存储),**编解码接缝**单点隔离为 `synthesizeYuv420`——真 H.264/HEVC(Vulkan Video 硬解最优/软解回退)是唯一替换点,上层零改动(`AudioRuntime` 的"自持播放、延后编解码"用到视频)。`VideoDecodeSystem`(纯 POD)产出每帧解码工作单。
    - **色彩转换**:`VideoColorConvertSystem`(纯 POD,确定性)平面 YUV420→RGBA8(BT.601),手算黑/白/红逐像素验。
    - **GPU 上传**:**自选最优=最大化复用**。色彩转换落 CPU 后,RGBA8 **原样喂既有 `UiImageUploadRuntime`**(仅加 `fillReadyVideo` 静态盖句柄,无新 Vulkan/SPIR-V),`VideoBindSystem`(结构同 `ImageBindSystem`)盖核心 `Sprite`——`UiVideoUploadRuntime` 与 YUV→RGB 着色器**不再需要**,留作后续 GPU 转换优化。这把"upload/render 做成系统"兑现为复用图像路径的 runtime+bind 对。
    - 端到端(无设备):`video_clock`→`mp4_demux`→`video_decode`(plan→ring→convert→bind)全确定性可验;门控 `video_upload` 在真实 GPU 上 YUV→RGBA8→`VkImage`→回读逐字节验过。新增测试 `render2d.ui.mp4_demux`/`video_decode`/`video_upload`,全 `-Werror` 通过;**全 23 个 ctest 绿**。`Render2D` 子模块指针未动;精简 `render2d_ui`(只 fast_math)与其纯 POD 测试不受影响(demux/decode/convert/bind 皆不拖 Vulkan/codec)。**已知简化**(记为后续,同 SDF/audio 的首版记法):合成解码器(真 codec 门控引入)、每帧新建 `VkImage`(纹理环复用)、BT.601 限幅/最近邻色度(BT.709/全幅/双线性)。

**补充（2026-12-21）**
19. ✅ **Grid 落地——模板走边表、布局走纯系统（§2.4/§8 的兑现）**。`grid-template-*` 变长 → `GridContainer` 只持 `id+generation` 句柄，轨道列表入 `Native/GridTemplateStore`（调用方提供 `GridTrack` arena + 槽表、零内部分配、不拖 McVector/MemoryCenter、不入伞头——与 `TextBuffer`/`AudioRuntime` 同范式）；`GridLayoutSystem` 纯 span 直写核心 `Transform`+`LocalBounds`（§1.3）。轨道模型：Px/Fr/Auto（Auto = 单跨项内容最大值，内容 = 显式 px `BoxSize`）；放置：0 基轨道索引 + span，双轴 `kGridAuto` 走行向自动流，溢出显式行即追加隐式 Auto 行；对齐复用 Flex 的 `kAlign*` 常量（stretch/start/center/end，容器默认 + 逐项覆盖）。无分配约束：放置/轨道尺寸/占用位图全是调用方 scratch span，隐式行上界 = 模板行数 + 子项数，不足即 `InsufficientCapacity`。显式越界 → `InvalidInput`。首版明确不做：minmax()/repeat()/命名线/网格区域、auto-flow column、dense 回填、多跨项的 Auto 内容贡献、负剩余收缩（同 Flex 批 2）。`GridTrack`/`GridTemplateView` 放在 `Component/Grid.hpp`（纯 POD、非组件），使边表与系统共享类型而不把 Native 拉进伞头。测试 `render2d.ui.grid_template_store`（生命周期/stale/容量）与 `render2d.ui.grid_layout`（显式+fr、自动流+隐式行、Auto 内容尺寸+span+对齐、三类错误路径），全 `-Werror` 通过。

20. ✅ **盒模型补全第一批：百分比尺寸 + min/max 约束（LayoutSystem / FlexLayoutSystem 消费）**。`kSizePercent` 不再"按 Auto 处理"：`BoxSize.width/height` 在 percent 模式下存 **0..1 分数**，块布局 Pass A 按父内容宽解析、Flex 按容器主/交叉轴解析。**百分比高度**遵循 CSS 的"确定高度链"规则：父链是 px、或最终落到 viewport 高度的 percent 才解析，父为 auto 时回退 auto——实现上 Pass A（自顶向下）顺带把每节点的"确定内容高"暂存进 `bounds[row]` 高度槽，Pass B（自底向上）在父被改写前读取该暂存，零额外存储。min/max 走共享辅助 `clampBoxExtent`（0 = 未设，min > max 时 max 胜，CSS 2.2 §10.4/10.7）：块布局两轴全模式钳制；Flex 钳 base、钳 grow 后的最终主轴尺寸、钳 stretch 交叉尺寸（**不做**规范的 freeze-再分配循环，记为首版简化）。Grid 轨道/内容的 percent 涉及循环依赖，本轮不做。测试 `render2d.ui.layout_sizing`（百分宽/高、min/max 钳制、auto 父回退、percent 链穿透）与 `render2d.ui.flex_sizing`（percent base、grow 后钳 max_w、stretch 钳 max_h、percent 交叉轴），全 `-Werror` 通过。

21. ✅ **Flex wrap + shrink 落地**。**wrap**：按 base 主轴尺寸贪心折行（`kFlexNoWrap/kFlexWrap`），每行独立做 justify/grow/shrink，行交叉尺寸 = 行内最大项交叉（stretch 撑到行高；全 auto 交叉的行高为 0，记为首版边界——内容交叉测量与 align-content 是后续），行间走 `gap_cross`。nowrap 即折行循环的单行退化，旧行为逐像素不变。**shrink**：负剩余按 **CSS scaled shrink factor**（shrink × base）加权分摊，结果钳 min/max、不下负，不做冻结-再分配（同 #20 记法）。零分配实现：行边界逐行重推（嵌套循环）而非存储。测试 `render2d.ui.flex_wrap`（两行折行+行高+行间距、等权收缩、加权收缩+min_w 钳制），全 `-Werror` 通过。

22. ✅ **SDF 虚线/点线边框落地**。`Border` 增 `dash_len` 字段（dashed = 实段长 / dotted = 圆点中心距，0 = 样式默认 3×宽 / 2×宽；**纯字段无默认初始化**——Strict POD trait 拒绝默认成员初始化，且 `-Werror` 下 `-Wmissing-designated-field-initializers` 要求全部指派点补字段）。`SdfMaterial` 第 0 行的两个 reserved 槽位就地改作 `border_style` + `dash_len`，**参数块仍 128 字节、std430 镜像不变**；`MaterialResolveSystem` 从 `Border.style/dash_len` 折叠（无边框时 style 归 None）。着色器：新增 `borderArcLength`——把圆角矩形边界参数化为**从顶边左端起顺时针的弧长**（四直边 + 四个四分之一圆弧，逐角半径），虚线/点线按**沿周长的弧长**生成图案；周期按周长**取整拟合**（dash 数四舍五入后均摊），消掉接缝撕裂。关键实现点：环内像素在盒**内部**，区域分类必须用"最近边界特征"（过角心双轴判定角弧，否则比较两轴穿透深度选直边），不能用外点测试。点线 = 环中线上的圆点（弧向 + 径向合成距离）。已知首版简化：弧长在外边界量取，角弧段在环宽方向上略有伸缩；零半径角点处点/段接缝退化（不断言）。`glslc` 离线重编译、SPIR-V 重新嵌入（223 + 2986 词）。测试：`sdf_material` 增 style/dash_len 折叠检查；`sdf_render`（真实 GPU）增虚线（段内红/段间透明/空心体）与点线（点上红/点间透明）像素回读，24 checks 全过。

23. ✅ **position: relative / absolute / fixed 落地**。新增 `Offset` 组件（`top/right/bottom/left` + `kEdge*` 位掩码——未置位的边即 auto）入 `BoxModel.hpp`；`LayoutSystem::run` 签名增 `offsets_` 跨度（五个既有调用点全部补零初始化跨度，行为不变）。**relative**：只作视觉偏移（left/top 胜 right/bottom），**兄弟仍按未偏移的盒堆叠**（游标推进用未偏移 y）。**absolute**：脱流——不计入父 auto 高（Pass B 跳过累加）、不推进堆叠游标（Pass C）；包含块 = **父 padding 盒**（首版近似 = 父边框盒，边框宽非布局输入；**未做**最近定位祖先上溯）；四边锚定（left 优先，次 right；top 优先，次 bottom），双边 + auto 宽**拉伸**，未置边回退静态位（x = 流内 x，y = 当前游标、不推进）。**fixed**：同 absolute 但包含块恒为 viewport。脱流盒的子树照常以其自身盒为容器布局（各 Pass 天然成立）。`kPositionSticky` 继续 deferred（依赖滚动状态）。测试 `render2d.ui.position`（脱流堆叠与父高、right/bottom 锚定、双边拉伸、fixed 越父锚定、relative 偏移不影响兄弟、静态回退 + 脱流盒的子布局），全 `-Werror` 通过。

24. ✅ **Grid minmax() + repeat() 落地**。**minmax**：`GridTrack` 增 `size_min/size_max`（0 = 未设；全指派点按 `-Wmissing-designated-field-initializers` 补齐），轨道求解（Px/Auto/Fr 分配）**之后**统一钳制——务实首版语义：Fr 按未钳制的固定和分配后再钳、**缺口不再分配**（与规范的 freeze-再分配不同，同 #20/#21 记法）；隐式行无轨道不钳。**repeat**：`GridTemplateStore::internRepeat(N, pattern, rows, ...)` 在 **intern 时**把列 pattern 展开为 N×len 个普通轨道（零内部分配不变：校验乘法溢出后直写调用方 arena），布局系统只见平铺轨道、零改动。**命名线/网格区域继续不做**——名字→数字是上游编译器职责（决策 #7 已定性），非运行时缺口。测试：`grid_template_store` 增 repeat 展开/计数 0 拒绝/arena 溢出；`grid_layout` 增 minmax 场景（px 抬 min、fr 盖 max、auto 盖 max、auto 行抬 min、钳后位置）。

25. ✅ **多行文本排版落地**。新增 `System/TextLayoutSystem.hpp`（纯 span→span，入伞头）：输入 UTF-8 字节流 + `TextStyle`（`line_height`/`align`/`white_space`/`letter_spacing` 字段本已存在，本轮首次被消费）+ `FontMetricsView` + 可用宽，输出行表 `TextLine{byte_offset,byte_count,width,x_offset}` 与汇总 `TextMetrics{line_count,max_line_width,content_height,line_height,ascent}`。**度量接缝**：`FontMetricsView`（共享 POD，非组件，GridTrack 模式）= 宿主字体运行时提供的 advance 表指针 + `fallback_advance`（缺字形用）+ `ascent`/`line_gap`——系统不碰字体文件/塑形引擎，同 Mp4Demux 的"宿主喂已合法数据"哲学。**行高解析链**：`style.line_height > 0` 优先，否则 `metrics.line_gap`，否则 1.2×pixel_size；`ascent` 缺省 0.8×pixel_size。**断点规则**（CSS 2.1 §16.6 精神）：空格是断点且**行尾空格悬挂不计宽**（扫描时空格自身不触发溢出判定；断点记 `pend_emit`（行尾 = 空格串起点）/`pend_resume`（下行起点 = 空格串后）/`pend_width` 三件套）；CJK（≥U+2E80）逐字可断；`\n` 硬换行；`kWhiteSpaceNoWrap`/`Pre` 只在 `\n` 断，Pre 保留行首空格。单码点超宽时强制独占一行（防死循环，CSS 的 overflow 行为近似）。**对齐**：center/right 在行提交时按 `available_width − width` 算 `x_offset`；justify 按 left（词距分配需塑形级信息，首版边界）。自带 UTF-8 解码器（坏字节 → U+FFFD 前进 1 字节，不产生致命错误——同 Mp4Demux 的容错读法）。零分配：行表/度量全写调用方缓冲，行容量不足 `InsufficientCapacity`。空输入 = 0 行。测试 `render2d.ui.text_layout`（合成等宽字体，场景：空格折行+行尾悬挂、center/right 偏移、nowrap 硬换行、CJK 逐字、超长词独占行、pre 保留空格、空输入、容量守卫），32 checks 全过。**下一步接缝**：`TextSystem`（→核心 `Text`）仍是单行；把行表逐行喂核心 `Text` 的多行渲染、以及字形级 advance 表的真字体运行时接入，都是宿主侧工作（决策 #16 的边表范式已就位）。

26. ✅ **inline / inline-block 流式布局落地**。两块。**(a) 原子盒行内流**：新增 `Component/Inline.hpp`——`kVerticalAlign{Baseline,Top,Middle,Bottom}` 常量 + 共享 POD `InlineBox{width,height,ascent,vertical_align}`（**非组件不注册**，GridTrack 模式：宿主把已测文本行（`TextLayoutSystem` 的 `TextLine`）、图标 px 盒、inline-block 子树的边框盒都折成 `InlineBox` 喂进来）；新增 `System/InlineLayoutSystem.hpp`（纯 span，入伞头，一次调用摆一个容器）：原子盒**贪心折行**（超容器宽的单盒独占一行并溢出，同 TextLayoutSystem 超长词），行模型按 CSS 2.1 §10.8 首版——行高 = 行内最大 height、行基线 = baseline 对齐盒的最大 ascent（无 baseline 盒即 0）；y 解析：baseline→`line_top + baseline − ascent`、top→行顶、bottom→`行高 − height`、middle→行内居中（规范是基线 + x-height/2，`InlineBox` 不含 x-height，居中为记明的近似）；无盒间距无行间距（调用方把 margin/leading 折进盒 extent，同 Flex gap 哲学）；折行边界逐行重扫（嵌套循环）而非存储，零分配（同 FlexLayoutSystem wrap 的手法）；产出直写核心 `Transform`+`LocalBounds`（一原子一行），`out_content_height` = Σ行高。**首版明确不做**：文本跨行碎行（完整 inline formatting context 是后续——宿主可先用 TextLayoutSystem 逐行碎好再喂）、`vertical-align` 的 px/sub/super/text-top/text-bottom。**(b) LayoutSystem 消费 `display`**：`kDisplayInline`/`kDisplayInlineBlock` 的行**退出块堆叠**——Pass B 不累加父 auto 高、Pass C 不推进堆叠游标（停在流位置，同脱流处理但无 Offset 逻辑），真实摆位由 InlineLayoutSystem 事后覆写；`kDisplayNone` 与 flex/grid display 值仍不在此消费（各有其系统/绘制阶段）。新增 `content_heights_` 跨度（空 = 禁用即旧行为；非空必须一行一项）：值 ≥ 0 的行其 **auto 高改用它**替代子堆叠和，负值 = 未测量照常堆叠——宿主二遍流程：先跑布局拿容器宽 → TextLayoutSystem/InlineLayoutSystem 测高 → 填 `content_heights_` → 重跑。**6 个既有调用点全部补空跨度**（layout_system / layout_sizing / position / integration / ecs_integration 测试 + grid_showcase 示例），行为逐像素不变。测试 `render2d.ui.inline_layout`（图标+文字混排的 baseline/bottom y 与 x 推进、贪心折行、超宽单盒、top/middle、空输入与守卫、inline 子项不进堆叠/父高、`content_heights_` 覆盖与回退、错长拒绝），47 checks 全过。

27. ✅ **alpha 混合落地——调研定调 + CPU/GPU 两半**。**调研结论**（联网核实）：① **预乘 alpha 是 2D 合成标准**——混合方程更简（GPU 帧缓冲与纹理以预乘形式存储才能正确混合与过滤，Smith 1995；Spine/Unity 文档同源），同一混合态兼容 normal/additive 利于合批，mipmap/线性过滤无黑边光晕；② **组透明的务实解是乘积下传**——Unity CanvasGroup 官方文档即"组 alpha 与各元素相乘"，重叠元素的真组透明只能 RenderTexture 离屏（浏览器 saveLayer 同理），实时 UI 引擎默认不接受这个逐帧成本；③ **画家序 + 稳定排序**是 retained UI 的标准做法（Clay 渲染命令流即画家序）。**架构支点**（读核心源码确认）：核心 `SortSystem` 是 **LSD 基数排序 = 稳定**，sort_key 仅 (layer8, material8, texture12, flags4)——**等键保持稠密输入序**，故 UI 的契约是"按画家序发射 sprite、共享等键（bindless 键把纹理折零）→ 稳定排序逐字节保序且天然最大合批"；核心 `VulkanGraphicsPipelineConfig` **无混合字段**（`blendEnable` 硬编码 `VK_FALSE`）且核心只读 → UI 自持混合管线（决策 #15 先例）。**CPU 半**：`System/PaintOrderSystem.hpp`（纯 span，入伞头）—— paint order = 前序 DFS、兄弟按 (z_index, row) 稳定排序（负 z 先、0/auto 按树序、正 z 后，子树整体连续即堆叠上下文分组；CSS 2.1 附录 E 首版，块/浮动/行内分层带与 position 门控 z、opacity/transform 触发上下文均记明不做）；opacity **乘积下传**（effective = 祖先积，Clamp01），零分配（3n 词 scratch：first_child + next_sibling + DFS 延迟兄弟栈，兄弟链表按行序稳定插入，病态扁平树 O(n·k) 记明）。`PaintSystem::runOrdered`：`out[i]` 由 `paint_order_[i]` 行构建（`source_id` 保留行号），折有效透明度入 alpha，`premultiply_=true` 时 RGB 按最终 alpha 预乘（整数 (c·a+127)/255；alpha 0 时 RGB 归零——预乘混合的硬要求）。`PngDecodeRuntime::decodeRgba8` 增 `premultiply_alpha_` 重载（PNG 是 straight，加载期转预乘是标准做法，省逐帧着色器工作；3 参旧签名原样转发）。**GPU 半**：`Native/UiBlendRenderRuntime.hpp`——**UI 自持 `vkCreateGraphicsPipelines`**（预乘 source-over：srcColor ONE / dstColor ONE_MINUS_SRC_ALPHA / ADD，alpha 同式），不复用核心管线运行时（无法表达混合态）；`shaders/blend.{vert,frag}`（逐顶点 straight RGBA → 片元 `rgb *= a` 预乘输出）离线 glslc 嵌入 `UiBlendShaders.hpp`（187+138 词）；一条 draw 画整个 quad 流——Vulkan 光栅化序保证同像素按图元提交序混合，恰是 PaintOrderSystem 产出的画家序；同步一次性离屏 + 回读（同 SDF 的 author/verify 定位）。隔离同 UiSdfRenderRuntime（门控 `render2d_ui_vulkan_support`，绝不入伞头）。测试：`render2d.ui.paint_order`（兄弟 z 重排、子树连续+嵌套透明度积、等 z 稳定+多根、守卫、runOrdered 的槽位/预乘/隐藏归零/越界拒绝）34 checks；`render2d.ui.alpha_blend`（真实 GPU：清屏不透明蓝 + 不透明红左半 + 50% 绿中半，回读验证 A 区纯红、重叠区 (128,128,0)、B 区 (0,128,128)、清屏区纯蓝、最终 alpha 全 255，**反序重画重叠区变纯红证明画家序**）14 checks；`png_decode` 增预乘场景（白@128 → 128/通道）。**已知后续**：真组透明（离屏合成，opacity<1 且有重叠兄弟才触发）、SDF 着色器的预乘输出改造（当前片元内 mix 语义需重述为预乘形式）、把 blend 态接进实例化批渲染主流（宿主工作）。

28. ✅ **overflow 裁剪 + 滚动容器落地——逐轴裁剪解析 + 滚动钳制平移 + GPU scissor**。三块。**(a) 裁剪解析**：`Component/Clip.hpp`——`ScrollOffset{x,y}` 注册组件（CSS scrollLeft/scrollTop 方向，px，内容上移/左移为正，钳制后恒 ≥ 0）+ `ClipRect` 共享 POD（GridTrack 模式，非组件不注册：世界空间半开矩形 [x0,x1)×[y0,y1)）；`System/ClipRectSystem.hpp`（纯 span，入伞头）正式消费此前无人读的 `LayoutMode.overflow_x/y`：`kOverflow{Hidden,Scroll,Clip}` 都裁剪**子孙（不裁自身）**到 padding 盒（= 元素盒，边框宽非布局输入，与 LayoutSystem 同近似），沿树**逐轴相交**——行的裁剪 = 父行裁剪，在父行裁剪的轴上再 ∩ 父行盒；`overflow-x:hidden` 只裁 x、y 原样下传；visible 不贡献；根从 viewport 矩形起；空交集折叠为零宽/高。`position:fixed` 行**逃逸祖先裁剪**（含块 = viewport，决策 #23 的延续，既不继承祖先裁剪也不再 ∩ 父盒）。盒取自核心 `Transform` 位置 + `LocalBounds` 范围的**轴对齐**近似（rotation/scale 与 `UiTransformSystem` 的 CSS affine 不参与裁剪，记为简化）。`ClipRect` 1:1 映射 `VkRect2D` scissor——矩形裁剪零额外几何、零模板缓冲。**(b) 滚动**：`System/ScrollShiftSystem.hpp`（纯 span，**就地改两跨度**：`scroll_offsets_` 钳后写回、`transforms_` 平移写回）：Pass 1 自底向上求子树盒并集（布局未平移坐标），Pass 2 自顶向下——scroll/hidden 容器（CSS：hidden 亦可编程滚动）的 `ScrollOffset` 钳进 `[0, 子树并集 − 容器盒]`（内容更短钳 0、非滚动轴强制归零；并集比较**平移不变**——祖先滚动把容器连同子树整体平移，故未平移并集在嵌套下仍有效），后代按 −offset 平移、容器自身不动、嵌套滚动容器的平移累加。`position:fixed` 行**逃逸祖先滚动**：不被祖先 offset 平移，其子树也**不计入**祖先的可滚动并集（fixed 子树旗标暂存于 shift_x、Pass 1 消费、Pass 2 覆写为真实平移，scratch 不变）。scratch = 6n float（子树并集 4n + 累加平移 2n），零分配（调用方提供）。滚轮/键盘输入**写** offset 是宿主交互工作（`EventRouteSystem` 已送事件），本系统只是纯布局后果。已知简化（首版记明）：容器 padding 不从可滚动余量中减除、负溢出（内容在容器原点上方/左方）不产生可滚动余量。**(c) GPU**：`UiBlendRenderRuntime` 重构出私有 `renderImpl`，新增 `renderQuadsClipped(quads, scissors, ...)`——每 quad 一个 `VkRect2D`，记录期逐 quad `vkCmdSetScissor`（**逐轴求交**钳到 target：负 offset 收缩 extent 而非平移窗口、完全在外折叠为零 extent）+ `vkCmdDraw(6, 1, i*6, 0)`，**在裁剪边界分批正是生产路径的做法**（imgui/Clay 式）；原 `renderQuads` 签名保留转发，无裁剪时仍一条 draw。推荐运行序：布局 → `ScrollShiftSystem` → `ClipRectSystem`（读平移后的世界盒）→ paint。隔离同 `UiSdfRenderRuntime`（门控 `render2d_ui_vulkan_support`，绝不入伞头；`Clip.hpp` 与两系统纯 POD 入伞头）。测试：`render2d.ui.clip_rect`（嵌套裁剪相交、逐轴独立、滚动钳制+平移、嵌套滚动累加、fixed 逃逸裁剪/滚动且 fixed 不撑大可滚动余量、守卫，33 checks）与 `render2d.ui.clip_render`（真实 GPU：50% 绿 quad 被 scissor 裁去右半，回读验窗口内混合 (128,128,0)、窗口外原色保留；负 offset scissor 收缩钳制不滑窗、完全越界 scissor 零绘制，13 checks），全 `-Werror` 通过。**已知后续**：滚动容器的虚拟化（超长列表按需实例化）；命中测试消费裁剪矩形已由决策 #29 落地。

29. ✅ **命中测试消费裁剪矩形落地——裁剪闭环合上**。`HitTestSystem::hitTest` 增 `clip_rects_` 跨度（`ClipRectSystem` 的逐行输出；**空 = 旧行为**，非空错长即 `InvalidInput`）：候选行除世界 AABB 外还须含指针于其裁剪矩形（半开区间；ClipRectSystem 折叠出的零 extent 矩形天然不含任何点）——被祖先 overflow 裁掉的像素不再可点，**命中与 scissor 绘制的可见性严格一致**；fixed 行的逃逸天然继承（其裁剪矩形已是 viewport，无需特判）。两个既有调用点（integration / event_bubbling）传空跨度，行为逐点不变。测试：`render2d.ui.clip_rect` 增 S8（可见部分命中、裁掉部分落空、空跨度旧行为、错长拒绝），33→40 checks；lean 32/32、debug 40/41（video_decode_hw 本机既知）。

30. ✅ **块流正确性包落地——border 参与布局 + box-sizing 语义 + 垂直 margin 折叠**。三块。**(a) 盒模型语义定正**：`LocalBounds` 正式为**边框盒**（此前 = padding 盒）；`Border` 四宽成真实布局输入（`borders_` 跨度，空 = 零边框；`border-style:none` 按 CSS 把 used width 归零）；`box_sizing` 正式消费——content-box（CSS 默认）：px/percent 宽/高设**内容**、边框盒 = 内容 + padding + border；border-box：直接设边框盒、内容 = 值 − padding − border（不下负）；fill（auto 宽）恒为包含块 − 水平 margin；min/max 在**属性域**钳制（content-box 钳内容、border-box 钳边框盒，CSS 2.2 §10.4/10.7）；absolute 包含块从"父边框盒近似"升级为**真 padding 盒**（边框宽已是布局输入）。**语义更正**：旧实现 px/percent 宽 = padding 盒（近 border-box 行为），现按 CSS 默认 content-box——`layout_sizing` 两个预期按 CSS 正确值更新（px 高 100 + pad 10 的父，子级 percent 高基准 80→100）。**(b) margin 折叠（CSS 2.1 §8.3.1 首版）**：相邻在流块级兄弟折叠（同号取大、异号相加——`collapseMargin` 满足结合律/交换律，链可任意成对折叠）；**穿透空盒**（零边框盒 + 无 padding/border + 无非折叠内容）自身上下 margin 并入链；父-首子顶折叠（无顶 border/padding 且非 BFC，BFC = 任一轴 overflow≠visible）、父-末子底折叠（另需 auto 高）；水平 margin 永不折叠；**根与首/末子照常折叠**（折叠链定位根自身，仅无 viewport margin 可折）；脱流盒不参与、inline 行断链（其 margin 属行级，InlineLayoutSystem 折入原子盒）；flex/grid 项 margin 不在此消费（各有其系统）。实现：Pass B 逆序维护每父"待折叠链"累加器（底链 + 首见旗标），逐行外呈 `eff_top/eff_bottom`；Pass C 以 eff 值算间隙，零高穿透盒不推进游标。**(c) scratch 1n→6n**（accum / open / eff_top / eff_bot / bot_chain / flags），9 个调用点全部更新（borders 跨度 + 6n scratch）。测试 `render2d.ui.block_flow`（border 参与、border-box 域、兄弟折叠正/负/混合、父-首/末子、穿透链、BFC 阻断、percent 两域、守卫，47 checks）；lean 33/33、debug 41/42（video_decode_hw 本机既知）。**已知后续**：ClipRectSystem 裁剪盒仍 = 边框盒（真 padding 盒裁剪待 `borders_` 接入）、ScrollShiftSystem 余量同理、flex/grid 的 border/box-sizing 消费随批次④⑤、clearance（float 的 clear）随批次⑧。
31. ✅ **固有尺寸落地——min/max-content、shrink-to-fit、aspect-ratio**。四块。**(a) 固有宽测量与 Pass 0**：`BoxSize.width_mode` 增 `kSizeMinContent/kSizeMaxContent`；新增共享 POD `IntrinsicSize{min_w,max_w}`（**非组件**，GridTrack 模式）与 `LayoutSystem` 可选跨度 `content_widths_`（空 = 禁用；`min_w < 0` = 该行无宿主测量、从在流子级推导）——宿主用 `TextMetrics.min_content_width` + 无折行测量的 `max_line_width`（或 InlineLayoutSystem 度量）喂入，宿主测量**优先**于子级推导（文本/行内内容树上看不见）。`LayoutSystem` 新增 **Pass 0（自底向上）**：逐行求 min/max-content **内容宽**——px 宽即固有（CSS Sizing 3 §5.2，在 box-sizing 域解析后折回内容域）；auto/percent/关键字取在流子级 margin-box 最大（percent 自底向上不可解按 auto，记为简化）；脱流与 inline 行不贡献（inline 由宿主测量承载）；结果**复用 eff_top/eff_bot 两个 scratch 槽**（Pass 0 写、Pass A 读、Pass B 覆写），accum/open_m 兼作父级最大值累加器——**scratch 仍 6n，零分配不变**。**(b) 关键字消费**：`width:min-content/max-content` 取 Pass 0 的测量/推导值；按 CSS Basic Box Model 3 §11"关键字值不受 box-sizing 影响，恒设内容盒"——两种 sizing 下边框盒都 = 固有值 + padding + border，min/max 仍在属性域钳制（content-box 钳内容、border-box 钳边框盒）。**(c) shrink-to-fit**：脱流 auto 宽（非双边锚定）与 inline-block auto 宽从"填满包含块"更正为 CSS 2.1 §10.3.7/10.3.9 的 `min(max(min-content, available), max-content)`，available 在**内容域**（包含块 − margin − 已设偏移 − padding − border，不下负）；双边锚定仍 stretch。**行为更正**：absolute auto 宽旧行为为 fill——现有断言零破坏（position_test S5 只断言高度/y），空内容 absolute/inline-block 现宽 0（CSS 一致）。**(d) aspect-ratio**：可选 `aspect_ratios_` 跨度（空 = 禁用；≤0 = 未设）——auto 高时把确定宽转成**首选**高（Pass B 内 `max(内容栈/测量, 宽/比)`，内容更高仍胜出；border-box 时比值作用于边框盒，CSS Sizing 4 §5.3）；首版只做宽→高方向，定值高忽略比值。**(e) `TextMetrics.min_content_width`**：最长不可断段宽——Normal 下空格后/CJK 逐字为断点（段 = 词或单 CJK 字）、NoWrap/Pre 只在 `\n` 断（段 = 整行，Pre 空格计入）；**断点快照回滚**：贪心折行在挂起断点处折行时断点后的码点会被下行重walk，`pend_seg` 快照恢复段累加器防重复计数（修复随测试落地暴露的真 bug）；max-content 宽由宿主以 `available_width <= 0` 的无折行测量遍取 `max_line_width`（不新增字段）。全部 9 个 `LayoutSystem::run` 调用点补两个空跨度（13 处调用表达式）。测试 `render2d.ui.intrinsic_sizing`（宿主测量关键字、box-sizing 两域、子级推导、stf 三中支/溢宽/border-box、inline-block、aspect-ratio 五场景、文本 min-content 六例、守卫、宿主优先，42 checks）；lean 34/34、debug 42/43（video_decode_hw 本机既知）。**已知后续**：`height:min/max-content` 未消费（按 auto）、flex/grid 不消费关键字（批次④⑤）、inline-block 的 stf 宽与其 InlineLayoutSystem 行内排布的交互（行内盒碎行）随批次⑥。
32. ✅ **position: sticky 落地——滚动约束位移**。新增 `StickySystem`（纯 span→span，scratch 3n float：累计平移 x/y + 子树深度，原地改写 transforms，入伞头）。**(a) 管线定位**：LayoutSystem 把 sticky 与 static 完全同构地在流布局（零改动，注释更新）；ScrollShiftSystem **先**跑（钳 offset、平移子树、并集算可滚余量）——sticky 位移在并集之后发生，故**永不改变滚动溢出区**（与 CSS 一致：stuck 位置不产生 overflow，不同于 relative）；StickySystem 紧随其后、在 ClipRectSystem/paint 之前。**(b) 内容域求值**：系统用已钳 offset 复算 ScrollShiftSystem 的逐行累计平移，再减回得到未平移坐标求约束——**关键坑**：ScrollShiftSystem 中"应用于行自身的平移"与"传给后代的平移"是两个值（scroller 自身不随自身 offset 移动），首版实现混为一谈导致 scrollport 原点偏了一个 offset，被测试当场抓获；现 tshift 槽存"传后代值"、行自身值经 `own_x/own_y`（= 父行的传后代值，fixed/根为 0）读取。约束公式（CSS Position 3 §3.5）：top 阈值目标 = scrollport 顶 + 已滚量 + inset，位移钳 [0, 包含块底 − 盒高 − 流位]（父级滚过即随内容滚走、绝不逃逸包含块）；bottom/left/right 对称（向上/左位移、钳于包含块顶/左）；双向锚定 top/left 优先（同 relative）；**阈值在零滚动时也生效**（CSS"最小满足位移"——根级 sticky `top:10` 静止时也压到 y=10，测试锁定）。scrollport = 最近**可滚祖先**（逐轴，直接复用 `ScrollShiftSystem::scrollable`：scroll/hidden 皆算）的 padding 盒；sticky 行自身可滚也不找自己；fixed 祖先断链（其子树不被外层滚动）回退 viewport（offset 0）。**(c) 边界**：只消费 `display:block` 的 sticky（inline 行归 InlineLayoutSystem、flex/grid 项归各自系统，随其批次补）；stuck 行整棵子树按深度连续区间平移（嵌套 sticky 自上而下即时生效、可组合）；兄弟堆叠不受位移影响（视觉位移，同 relative）。测试 `render2d.ui.sticky`（吸顶/未达阈值/包含块钳制/吸底与释放/横向/嵌套最近者胜/fixed 断链/子树随行/非块级忽略/根级阈值/守卫，22 checks，全程走 Layout→ScrollShift→Sticky 真流水线）；lean 35/35、debug 43/44（video_decode_hw 本机既知）。
33. ✅ **Flex 规范细节落地——盒模型消费、freeze-再分配、align-content、首基线对齐**。**(a) 签名与 scratch**：`FlexLayoutSystem::run` 6→12 参——新增 `paddings_`/`margins_`（必须一行一项）、`borders_`（空 = 零边框，style none 即 used 0）、`layout_modes_`（只消费 `box_sizing`，空 = 全 content-box）、`baselines_`（空 = 关，条目 <0 = 该项无基线）、`scratch_`（**5n float**：当前边框盒主轴尺寸 / 冻结旗标 / 行末索引·行交叉·行 ascent 三个按**行首槽位**存储）。**(b) 盒模型**：每项 extras = 该轴 padding+border；基尺寸 = basis≥0 取 basis，否则 BoxSize 主轴 spec（px/percent 容器/auto 仍 0——内容测量接缝留后续）；`clampMainBb/clampCrossBb` 在 **box-sizing 域**钳制——content-box 钳内容后加回 extras、border-box 钳边框盒且不下于 extras（CSS：边框盒不可小于 padding+border）；margin 计入 outer（flex **永不折叠**），折行按 outer base 贪心、剩余空间按 outer 计。**(c) freeze-再分配（CSS Flexbox §9.7）**：因子符号由初始 free 一次性定（grow/shrink 不中途切换）；每轮把未冻结项**重置回 base** 重算剩余（冻结项按钳后值）、按因子分摊、钳制者冻结，迭代至无新冻结（上限 line_count+1 次）——这更正了 #20/#21 记明的"单趟不再分"简化：wrap 测试 S3 预期随之按 CSS 更正（B 冻结后 −25 再分给 A：75→**50**）；grow 池按 CSS 乘 min(Σg,1)（Σgrow<1 只分该比例，余量留给 justify——justify 仍在整行 Σgrow==0 时才消费剩余，旧语义保留）。**(d) align-content**：`FlexContainer` 尾字段追加（旧指派初始化默认 0=stretch=CSS 初始值，dash_len 先例）——free = 容器交叉 − (Σ行交叉 + gap_cross×(L−1))；stretch 每行 += free/L、center/end 加偏移、space-between 行间加距（均仅 free>0 生效，space-between 退化 start）；nowrap 单行恒 = 容器交叉（align-content 不适用，CSS）。wrap 测试 S1 预期按 CSS 初始值更正（行交叉 30/40 各 +12.5，line2 y 55→**67.5**）。**(e) 首基线对齐**：`kAlignBaseline`（row 向；column/无基线跨度/条目 <0 均退 start）；行 ascent = 基线组最大基线值、行交叉 = max(非基线项 outer 交叉, ascent+最大 descent)；落子 pos = 行原点 + (ascent − baseline_i)；**margin 不参与基线数学**（记明简化）。**关键坑**：nowrap 单行初版漏算行 ascent（恒 0）致基线对齐负位移，被测试抓获——ascent 现对 nowrap/wrap 都计算，仅行跨取值不同；另一坑：switch 缺 `kAlignContentStart` 分支落入 default=stretch，同样被测试抓获。**已知后续**：auto 主轴尺寸仍按 0（内容尺寸依赖固有测量接缝）、baseline 组与非基线项混排的完整 CSS 行高算法、reverse/order。测试 `render2d.ui.flex_spec`（content-box/border-box 基尺寸、margin 吃剩余、shrink/grow 冻结再分配、Σgrow<1、align-content 五式、基线对齐+无基线回退、守卫，33 checks）；既有 flex_layout/flex_sizing/flex_wrap 与 grid_showcase 调用点全部补跨度（无 pad/border/margin 场景语义逐像素不变）；lean 36/36、debug 44/45（video_decode_hw 本机既知）。
34. ✅ **Grid 补全落地——column flow / dense 回填、半显式放置、多跨 Auto 赤字、盒模型消费、subgrid 接缝**。**(a) 自动流与回填**：`Component/Grid.hpp` 正式启用 `kGridAutoFlowColumn` 并增 `kGridAutoFlowDense` 位标志（写入 `GridContainer.flags`）。列向流固定模板行数（0 行判 `InvalidInput`），溢出追加隐式 Auto 列，容量上界对称改为 `col_cap = template.column_count + count`、`row_cap = template.row_count`；行向流上界不变（`col_cap = column_count`、`row_cap = row_count + count`）。置 `kGridAutoFlowDense` 时每个自动项游标重置到 `(0,0)` 回填先前的空洞（行/列两轴对称）。新增 Pass 1b 支持**半显式放置**（单轴显式锁定、另一轴 `kGridAuto` 从 0 扫描首个空闲槽）。**(b) 多跨 Auto 贡献（CSS Grid §12.4-12.5 首版）**：Pass 3b 先累加单跨项，Pass 3c 按**升序 span**（`2..max_span`，无额外分配）对每跨项算赤字 `needed − (Σspanned + gap×(span−1))` 并均摊到所跨 Auto/隐式轨道；既有 `grid_layout` S3 多跨项宽 10 − gap 10 = 赤字 0，旧预期逐像素不变。Fr 分配合并为对称的 `distributeFrTracks`（行列统一，隐式轨道视作 Auto 不参 Fr）。**(c) 盒模型消费**：`GridLayoutSystem::run` 新增 4 个可选跨度 `paddings_`/`margins_`/`borders_`/`layout_modes_`（空 = 零/content-box，非空错长 `InvalidInput`），语义与决策 #33 完全对齐（`border:none` 归零、content-box/border-box 属性域 `clampBoxExtent`）；Auto 轨道内容贡献取 outer margin-box 宽/高，stretch 扣 margin 后在属性域钳制，start/center/end 按 margin-box 对齐单元。**(d) subgrid 接缝**：新增 `ResolvedTracks{column_count,row_count}` 可选尾参 `out_resolved_`（默认 nullptr）汇报包含隐式轨的最终轨数（轨道尺寸已在 `scratch_column_sizes_`/`scratch_row_sizes_` 中），并加零分配辅助 `sliceSubgridTracks(parent_sizes, start, span, out_tracks)` 将父网格已解析轨道切片转成固定 `kGridTrackPx` 轨道喂给子 `GridTemplateView`，实现嵌套 subgrid 逐像素对齐。测试 `render2d.ui.grid_spec`（列向隐式列、行/列 dense 回填、半显式、升序多跨 Auto、盒模型全量、subgrid 接缝与守卫，66 checks）；既有 `grid_layout` 与 `grid_showcase` 调用点补空跨度、语义零变化；lean 37/37、debug 45/46（video_decode_hw 本机既知）、tidy 零告警、约束扫描通过。
35. ✅ **完整 Inline Formatting Context（IFC）落地——跨项文本碎行、行内盒装饰切割、strut 行高模型**。保留既有原子盒 `InlineLayoutSystem` 零改动，新增 `System/IfcLayoutSystem.hpp`（纯 span、零分配、入伞头）及 `Component/Inline.hpp` 中的共享非组件 POD（`IfcItem`/`IfcContainer`/`IfcFragment`/`IfcLineBox`/`IfcMetrics`）。**(a) 跨项碎行**：单一线性流混合 `kIfcItemText`（UTF-8 切片）、`kIfcItemAtomic`（图标/inline-block 及其四向 margin）与 `kIfcItemInlineStart/End`（非替换行内盒 `<span>`，栈深上限 `kIfcMaxInlineDepth = 16`）；文本与原子盒共享同一行游标，在空格、CJK（≥U+2E80）、原子盒前后与 `\n` 处拆行，同行连续文本片自动合并为单个 `IfcFragment`，换行时自动修剪行尾悬挂空格（`white_space:Pre` 除外），超宽单词逐码点硬断。**(b) 行内盒 padding/border/margin（CSS `box-decoration-break:slice`）**：左 `margin/border/padding` 仅落首片、右 `padding/border/margin` 仅落末片，跨行时每行产出独立 `kIfcFragInlineBox` 边框盒矩形；若行内盒开启后首个词元即触发换行，延迟开启机制确保其整块落入下行而不留空残桩；垂直 padding/border 只撑开 `kIfcFragInlineBox` 视觉高、不撑高行盒（CSS 2.1 §10.6.1）。**(c) Strut 行高模型（CSS 2.1 §10.8.1）**：每条非空行以 `container.strut_line_height`/`strut_ascent` 为下限基线骨架；文本片用 CSS 半行距 `(line_height − pixel_size) / 2` 对齐基线；基线对齐原子盒计入上下 margin；top/middle/bottom 原子盒在最终行高内精确定位；支持 `text-align: left/center/right`（justify 回退 left）。入口预扫校验所有切片越界与 `InlineStart/End` 配对。测试 `render2d.ui.ifc_layout`（图标两侧文本碎行与合并、行尾空格修剪、跨行 `<span>` 切片、延迟开启免残桩、strut 与四式 vertical-align、对齐/CJK/硬断、守卫，79 checks）；lean 38/38、debug 46/47（video_decode_hw 本机既知）、tidy 零告警、约束扫描通过。
36. ✅ **断行规则完整化 + 真实字体塑形/匹配接缝落地**。保留既有 `TextLayoutSystem` 零改动，在 `Component/Typography.hpp` 新增共享非组件 POD（`KerningPair`/`ShapedGlyph`/`FontFaceDescriptor`/`TextLayoutOptions`/`AdvancedTextLine`）及常量（`kTextOverflow*`/`kWordBreak*`/`kHyphens*`/`kTextLineFlag*`），新增 `System/TextShapingLayoutSystem.hpp`（纯 span、零分配、入伞头，绝不引入 FreeType/HarfBuzz 破坏 lean 构建）。**(a) UAX #14 核心断行**：`canBreakBetween(prev, next, word_break)` 覆盖 LB12/12a（NBSP U+00A0 / WJ 胶水前后不断）、LB13（中西文闭标点/行首禁则 CL/CP/EX/IS/NS 不落行首）、LB14（中西文开括号/引号 OP 不留行尾）、LB21（连字符 `-`/U+2010 后可断且保护负数 `-5`）、CJK ID 逐字断行；消费 `kWordBreak{Normal,BreakAll,KeepAll}` 与 `kHyphensManual`（U+00AD 软连字符未断时零宽，选为断点时加 `-` 宽并置 `kTextLineFlagHyphenated`）。**(b) `text-overflow: ellipsis`**：单行 `NoWrap` 溢出或 `max_lines` 末行仍有剩余时，按 `available_width − ellipsis_width` 回退截断并置 `kTextLineFlagEllipsized`。**(c) 塑形与字体匹配接缝**：`layoutAdvanced` 在码点路径叠加 `KerningPair` 字距微调；`layoutShaped` 消费宿主 HarfBuzz 级产出的 `ShapedGlyph` 序列（自带 kerning、连字多字节单 cluster、逐字形回退 `font_id`），严格按 cluster 边界执行 UAX #14 折行与省略号，输出字节区间与字形区间；`FontMatchSystem` 实现 CSS Fonts 4 §5.2 字重/样式优先匹配与按码点区间的字体回退链查找。测试 `render2d.ui.text_shaping_layout`（98 checks）；lean 39/39、debug 47/48（video_decode_hw 本机既知）、tidy 零告警、约束扫描通过。
37. ✅ **float + clear + BFC 落地**。新增 `Component/Float.hpp`（注册 Strict POD 组件 `FloatStyle{float_mode, clear_mode, bfc_flags}` 及共享非组件 POD `FloatExclusion`/`FloatBand`）与 `System/FloatLayoutSystem.hpp`（纯 span、零分配、入伞头，直写核心 `Transform`+`LocalBounds` 及已放置排除区 `out_exclusions_`）。**(a) 浮动放置（CSS 2.1 §9.5.1）**：左右浮动尽量上浮但不越过前序在流块底边或前序浮动顶边（规则 5 顶边单调），可用水平带宽不足时按相交浮动的最小底边逐段下沉。**(b) Clearance（CSS 2.1 §9.5.2）**：`clear: left/right/both` 推进至对应侧浮动的最低底边，对在流块与后续浮动均生效，且阻断跨越清除边界的外边距折叠。**(c) BFC 避让与包裹（CSS 2.1 §9.5 / §10.6.7）**：触发 BFC 的在流子项（`kBfcRoot` / `overflow!=visible` / `display:inline-block`）自动宽收缩至浮动旁可用带宽、定宽放不下时下沉至浮动下方；非 BFC 块保持全宽滑过浮动后方，行盒可经 `availableBandAt(container, exclusions, y, h)` 查询浮动旁可用水平带；容器 `establishes_bfc = true` 时 `out_content_height_` 包裹所有浮动底边，否则按正常流收口。测试 `render2d.ui.float_bfc`（44 checks）；lean 40/40、debug 48/49（video_decode_hw 本机既知）、tidy 零告警、约束扫描通过。
38. ✅ **table + multi-column + writing-mode 落地**。新增 `Component/TableMultiCol.hpp`（注册 Strict POD 组件 `TableContainer`/`TableCell`/`MultiColContainer`/`WritingModeStyle` + 非组件共享 POD `TableResolved`/`MultiColResolved`/`LogicalRect`）与 `System/TableMultiColSystem.hpp`（纯 span、零分配、入伞头，直写核心 `Transform`+`LocalBounds`）。**(a) TableLayoutSystem（CSS 2.1 §17.5.2）**：`kTableLayoutFixed` 首行显式宽 + 自动列均分剩余；`kTableLayoutAuto` 按单元格 min/max 固有宽求解（单跨先种子、多跨按升序 span 均摊赤字——并在 min 抬升 `col_max` 后重算 `cur_max` 防双重加宽，测试当场抓获；再按目标表宽与 `sum_min`/`sum_max` 区间插值或比例扩展）；支持 `rowspan` 赤字、`border-separate`（(N+1)×spacing）与 `border-collapse`（spacing 0）。**(b) MultiColLayoutSystem（CSS Multi-column 1）**：按 `column_count`/`column_width`/`column_gap` 求解实际列数与列宽；`max_height <= 0` 按均高均衡分栏、`max_height > 0` 按定高溢列；可选 `column_span_all_` 实现 `column-span: all` 跨栏分段。**(c) WritingModeSystem（CSS Writing Modes 4）**：将逻辑矩形 `(inline_start, block_start, inline_size, block_size)` 映射为物理坐标，覆盖 `horizontal-tb`（LTR/RTL）、`vertical-rl`（LTR/RTL，传统中文竖排）与 `vertical-lr`（LTR/RTL）。测试 `render2d.ui.table_multicol_writing`（57 checks）；lean 41/41、debug 49/50（video_decode_hw 本机既知）、tidy 零告警、约束扫描通过。
39. ✅ **滚动与工程化落地——滚动条部件、scroll-snap、平滑滚动、滚动虚拟化、增量布局/失效重算**。扩充 `Component/Clip.hpp`（新增注册 Strict POD 组件 `ScrollbarStyle`/`SmoothScrollState`/`ScrollSnapConfig`/`LayoutDirty` 与非组件共享 POD `ScrollbarMetrics`/`ScrollSnapItem`/`VirtualWindow`/`LayoutCacheEntry`），新增 `System/ScrollEngineeringSystem.hpp`（纯 span、零分配、入伞头）。**(a) ScrollbarSystem**：计算纵/横滚动条轨道与滑块几何（比例缩算、`min_thumb_length` 钳制、`auto_hide`），提供 `thumbDeltaToScrollDelta` 拖动逆映射。**(b) ScrollSnapSystem（CSS Scroll Snap 1）**：支持 `kScrollSnapMandatory` 与带 `proximity_threshold` 的 `kScrollSnapProximity`，消费每项 `start/center/end` 对齐与 `scroll-padding-start/end`。**(c) SmoothScrollSystem**：`stiffness > 0` 走半隐式弹簧阻尼（`damping <= 0` 自动取临界阻尼 `2*sqrt(k)`）、`stiffness <= 0` 走指数平滑，收敛后自动归零 `active` 实现零漂移与空闲跳过。**(d) VirtualScrollSystem**：`computeUniform` 以 O(1) 计算十万级等高列表可见窗口与首项偏移；`buildPrefixOffsets` + `computeVariable` 以二分 O(log N) 计算变高列表可见窗口与 overscan。**(e) IncrementalLayoutSystem**：`planRelayout` 检测输入哈希与可用约束变更，沿前序 `parent_rows_` 自底向上传播 `kDirtySubtree`、自顶向下标记 `kDirtyRelayout` 并级联父级自脏子树，**干净分支完全跳过**；`commitRelayout` 仅更新已重排行的缓存并递增 `generation` 后清脏位。测试 `render2d.ui.scroll_engineering`（62 checks）；lean 42/42、debug 50/51（video_decode_hw 本机既知）、tidy 零告警、约束扫描通过。
40. ✅ **FreeType + HarfBuzz + SheenBidi 真实字体塑形运行时接入——直接复用 Render2D 核心**。UI 作为 Render2D 的扩充层，**不在 `ui/third_party/` 重复拉取字体库**，而是通过门控选项 `RENDER2D_UI_BUILD_FONT_RUNTIME`（默认 ON）在 `../Render2D/third_party/{freetype,harfbuzz,sheenbidi}` 就位时打开核心 `RENDER2D_BUILD_FONT_RUNTIME=ON`（若子模块未拉取如浅克隆 CI，自动回退 OFF 保证构建不炸），并暴露隔离目标 `render2d_ui_font_support`（`Render2D::UI::FontSupport`，链接核心 `render2d_font_runtime_support`）；精简 `render2d_ui` 与伞头 `UI.hpp` 零改动、完全隔离。新增 `Native/UiFontShapeRuntime.hpp`（组合核心 `Render2D::FontShapeRuntime` + `BidiItemizeRuntime` + `Utf8DecodeSystem`，内部草稿全部用 `Render2D::McVector` 守零 `std::vector` 红线）：**(a) 真实度量**：`loadFontFromMemory` 加载 TTF/OTF 字体，`buildFontMetricsView` 用真实 FreeType/HarfBuzz 字形 advance 与行度量填充 `UI::FontMetricsView` 供 `TextLayoutSystem`/`IfcLayoutSystem` 消费；**(b) 真实塑形**：`shapeUtf8` 走核心 `Utf8DecodeSystem → BidiItemizeRuntime (SheenBidi) → FontShapeRuntime (HarfBuzz)`，把核心的 run 内码点 cluster 映射为 UTF-8 字节偏移 cluster 产出 `UI::ShapedGlyph`，直接喂给 `AdvancedTextLayoutSystem::layoutShaped` 做 UAX #14 折行与省略号；**(c) 多字体回退链**：`shapeUtf8WithFallback` 调用 `FontMatchSystem` 逐码点选面、切分最大同字体段分别经 HarfBuzz 塑形，保留逐字形 `font_id` 与全局字节 cluster；**(d) 光栅直通**：`coreShaper()` 直接暴露核心 FreeType 光栅化器（`rasterizeGlyph`）。测试 `render2d.ui.font_shape_runtime`（43 checks，本机真实 `arial.ttf` + `consola.ttf` 跑通；无系统字体环境优雅跳过）；lean 42/42、debug 51/52（video_decode_hw 本机既知）、tidy 零告警、约束扫描通过。

---

*本文件为设计阶段产物，落地以代码与后续 ADR 为准。*
