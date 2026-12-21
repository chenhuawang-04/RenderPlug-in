// render2d.ui.compile_smoke -- compile-time proof that every batch-1 UI component
// is a supported Strict POD in the (VulkanNativeProvider, Dim2) domain. Mirrors
// the core's compile_smoke: it has no runtime behavior, it just must compile.

#include <Render2D/UI/UI.hpp>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;

template<class Component>
inline constexpr bool kIsSupported = Render2D::UI::SupportedUiComponent<Provider, Dim, Component>;

static_assert(kIsSupported<Render2D::UI::Node<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::Hierarchy<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::ElementId<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::ClassList<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::Name<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::Interactable<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::EventMask<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::InputState<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::BoxSize<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::Padding<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::Margin<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::Border<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::LayoutMode<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::ZIndex<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::Offset<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::Background<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::Opacity<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::Visibility<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::FlexContainer<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::FlexItem<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::GridContainer<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::GridItem<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::TextStyle<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::TextContent<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::ImagePng<Provider, Dim>>);
static_assert(kIsSupported<Render2D::UI::Transition<Provider, Dim>>);

// Routing records are plain (non-component) Strict PODs (Event.hpp rationale).
static_assert(Render2D::StrictPodComponent<Render2D::UI::UiEvent>);
static_assert(Render2D::StrictPodComponent<Render2D::UI::DispatchedEvent>);

// An unsupported domain must NOT satisfy the concept.
struct NotAProvider {};
static_assert(!Render2D::UI::SupportedUiComponent<NotAProvider, Dim, Render2D::UI::Node<NotAProvider, Dim>>);

} // namespace

int main()
{
    return 0;
}
