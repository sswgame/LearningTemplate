#include "pch.h"

#include "Editor/EditorModuleUnloadSubsystem.h"

#include "Editor/Common/EditorExtensionRegistry.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Popup/EditorPopupSubsystem.h"
#include "Editor/Common/Widgets/PropertyGrid/PropertyDrawerSubsystem.h"
#include "Editor/Common/Workspace/EditorContext.h"
#include "Editor/Common/Workspace/EditorDefaultObjectSubsystem.h"
#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"
#include "Editor/EditorBuiltinSubsystems.h"
#include "Editor/Panels/Inspector/Model/InspectorComponentSubsystem.h"

#include "Engine/Reflection/TypeRegistry.h"

namespace sw::editor
{
    span<const utf8* const> EditorModuleUnloadSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { EditorPanelRegistrySubsystem::kSubsystemName, EditorPopupSubsystem::kSubsystemName, InspectorComponentSubsystem::kSubsystemName, PropertyDrawerSubsystem::kSubsystemName, EditorDefaultObjectSubsystem::kSubsystemName, EditorExtensionHostSubsystem::kSubsystemName };
        return kArrDependency;
    }

    EditorModuleUnloadSubsystem::EditorModuleUnloadSubsystem( EditorContext& context )
        : _context{ context }
        , _registrationRemovedSubscription{}
        , _moduleUnloadingSubscription{}
    {
    }

    EditorModuleUnloadSubsystem::~EditorModuleUnloadSubsystem() = default;

    SubsystemInitResult EditorModuleUnloadSubsystem::initializeSubsystem()
    {
        TypeRegistry& types              = editor::getSubsystem<TypeRegistry>();
        _registrationRemovedSubscription = types.subscribeModuleObjectsDetached( SW_DELEGATE_METHOD( TypeRegistry::ModuleUnloadingDelegate, &EditorModuleUnloadSubsystem::onModuleObjectsDetached, this ) );
        _moduleUnloadingSubscription     = types.subscribeModuleUnloading( SW_DELEGATE_METHOD( TypeRegistry::ModuleUnloadingDelegate, &EditorModuleUnloadSubsystem::onModuleUnloading, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void EditorModuleUnloadSubsystem::shutdownSubsystem()
    {
        _moduleUnloadingSubscription     = Subscription{};
        _registrationRemovedSubscription = Subscription{};
    }

    void EditorModuleUnloadSubsystem::onModuleObjectsDetached( string_view /*moduleName*/ )
    {
        // 매니저마다 목록의 세대 번호와 맞춘다 — 바뀐 종류만 다시 짓는다.
        EditorBuiltinSubsystems::syncExtensionRegistrations( _context );
    }

    void EditorModuleUnloadSubsystem::onModuleUnloading( string_view /*moduleName*/ )
    {
        _context.getSubsystem<EditorDefaultObjectSubsystem>().clear();
    }
} // namespace sw::editor
