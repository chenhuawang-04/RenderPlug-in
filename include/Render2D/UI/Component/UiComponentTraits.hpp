#pragma once

// Render2D::UI -- component traits + concept, mirroring the core
// Render2D::ComponentTraits / SupportedRenderComponent pattern.
//
// Decision (UI_DESIGN.md §1.1): every UI component is
// `template<class Provider, class Dim> struct Xxx`, carrying the same two
// compile-time tags as the core so they can be lowered straight into core
// components at the Bridge boundary. We reuse the core's StrictPodComponent
// concept and SupportedRenderDomain gate verbatim -- a UI component is exactly
// a core-grade Strict POD that additionally opts in via UiComponentTraits.

#include <Render2D/Component/StrictPod.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <type_traits>

namespace Render2D::UI {

template<class Provider, class Dim, class Component>
struct UiComponentTraits {
    static constexpr bool kSupported = false;
};

template<class Provider, class Dim, class Component>
inline constexpr bool kSupportedUiComponent =
    UiComponentTraits<Provider, Dim, std::remove_cvref_t<Component>>::kSupported;

template<class Provider, class Dim, class Component>
concept SupportedUiComponent =
    Render2D::SupportedRenderDomain<Provider, Dim> &&
    Render2D::StrictPodComponent<std::remove_cvref_t<Component>> &&
    kSupportedUiComponent<Provider, Dim, Component>;

template<class Provider, class Dim, class Component>
consteval void requireSupportedUiComponent()
{
    static_assert(Render2D::SupportedRenderDomain<Provider, Dim>,
        "Render2D::UI component requires a supported Provider/Dim domain.");
    static_assert(Render2D::StrictPodComponent<std::remove_cvref_t<Component>>,
        "Render2D::UI component must satisfy StrictPodComponent.");
    static_assert(kSupportedUiComponent<Provider, Dim, Component>,
        "Unsupported Render2D::UI component for this Provider/Dim domain.");
}

} // namespace Render2D::UI

// Register a `template<class Provider, class Dim> struct TypeName` UI component:
// gates kSupported on the core domain + Strict POD, exactly like the core macro
// would. Invoke inside `namespace Render2D::UI`, after the struct definition.
#define RENDER2D_UI_REGISTER_COMPONENT(TypeName)                               \
    template<class Provider, class Dim>                                        \
    struct UiComponentTraits<Provider, Dim, TypeName<Provider, Dim>> {         \
        static constexpr bool kSupported =                                     \
            Render2D::SupportedRenderDomain<Provider, Dim> &&                  \
            Render2D::StrictPodComponent<TypeName<Provider, Dim>>;             \
    }
