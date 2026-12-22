#pragma once

// Render2D::UI -- public umbrella header for the component library.
//
// Includes the batch-1 UI-only components (the CSS/box/tag/event concepts the
// core has no type for), the event types, and the pure systems. The systems read
// these UI inputs and write the CORE render components directly (Transform /
// LocalBounds / Sprite) -- there is no bridge and no duplicate geometry type.
//
// Per the isolation discipline (UI_DESIGN.md §9) this umbrella must NEVER include
// any Native decode backend (libpng/zlib, audio) -- those live behind internal
// targets only, exactly like the core keeps FreeType/SDL out of Render2D.hpp.

#include "Render2D/UI/Component/Animation.hpp"
#include "Render2D/UI/Component/BoxModel.hpp"
#include "Render2D/UI/Component/Clip.hpp"
#include "Render2D/UI/Component/Flex.hpp"
#include "Render2D/UI/Component/Float.hpp"
#include "Render2D/UI/Component/Grid.hpp"
#include "Render2D/UI/Component/Hierarchy.hpp"
#include "Render2D/UI/Component/Inline.hpp"
#include "Render2D/UI/Component/Interaction.hpp"
#include "Render2D/UI/Component/Material.hpp"
#include "Render2D/UI/Component/Media.hpp"
#include "Render2D/UI/Component/TableMultiCol.hpp"
#include "Render2D/UI/Component/Tag.hpp"
#include "Render2D/UI/Component/Transform2D.hpp"
#include "Render2D/UI/Component/Typography.hpp"
#include "Render2D/UI/Component/UiComponentTraits.hpp"
#include "Render2D/UI/Component/Visual.hpp"

#include "Render2D/UI/Event/Event.hpp"

#include "Render2D/UI/System/AnimationSystem.hpp"
#include "Render2D/UI/System/ClipRectSystem.hpp"
#include "Render2D/UI/System/EventRouteSystem.hpp"
#include "Render2D/UI/System/FlexLayoutSystem.hpp"
#include "Render2D/UI/System/FloatLayoutSystem.hpp"
#include "Render2D/UI/System/GridLayoutSystem.hpp"
#include "Render2D/UI/System/HitTestSystem.hpp"
#include "Render2D/UI/System/IfcLayoutSystem.hpp"
#include "Render2D/UI/System/InlineLayoutSystem.hpp"
#include "Render2D/UI/System/ImageBindSystem.hpp"
#include "Render2D/UI/System/LayoutSystem.hpp"
#include "Render2D/UI/System/MaterialResolveSystem.hpp"
#include "Render2D/UI/System/PaintOrderSystem.hpp"
#include "Render2D/UI/System/PaintSystem.hpp"
#include "Render2D/UI/System/ScrollEngineeringSystem.hpp"
#include "Render2D/UI/System/ScrollShiftSystem.hpp"
#include "Render2D/UI/System/StickySystem.hpp"
#include "Render2D/UI/System/StyleResolveSystem.hpp"
#include "Render2D/UI/System/TableMultiColSystem.hpp"
#include "Render2D/UI/System/TextLayoutSystem.hpp"
#include "Render2D/UI/System/TextShapingLayoutSystem.hpp"
#include "Render2D/UI/System/TextSystem.hpp"
#include "Render2D/UI/System/UiTransformSystem.hpp"
#include "Render2D/UI/System/VideoBindSystem.hpp"
#include "Render2D/UI/System/VideoClockSystem.hpp"
#include "Render2D/UI/System/VideoColorConvertSystem.hpp"
#include "Render2D/UI/System/VideoDecodeSystem.hpp"
#include "Render2D/UI/System/VideoDemuxSystem.hpp"
