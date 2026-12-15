#include "pch.h"

#include "Editor/EditorModuleUnloadSubsystem.h"

#include "Editor/Common/EditorExtensionRegistration.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Popup/EditorPopupSubsystem.h"
#include "Editor/Common/Widgets/PropertyGrid/PropertyDrawerSubsystem.h"
#include "Editor/Common/Workspace/EditorDefaultObjectSubsystem.h"
#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/EditorBuiltinSubsystems.h"
#include "Editor/Panels/Inspector/Model/InspectorComponentSubsystem.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"

namespace sw::editor
{
    span<const utf8* const> EditorModuleUnloadSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { EditorPanelRegistrySubsystem::kSubsystemName, EditorPopupSubsystem::kSubsystemName, InspectorComponentSubsystem::kSubsystemName, PropertyDrawerSubsystem::kSubsystemName, EditorDefaultObjectSubsystem::kSubsystemName, EditorExtensionHostSubsystem::kSubsystemName };
        return kArrDependency;
    }

    EditorModuleUnloadSubsystem::EditorModuleUnloadSubsystem()
        : _registrationRemovedSubscription{}
        , _moduleUnloadingSubscription{}
    {
    }

    EditorModuleUnloadSubsystem::~EditorModuleUnloadSubsystem() = default;

    SubsystemInitResult EditorModuleUnloadSubsystem::initializeSubsystem()
    {
        using PhaseDelegate                   = ModuleRegistrationHostSubsystem::ModulePhaseDelegate;
        ModuleRegistrationHostSubsystem& host = editor::getSubsystem<ModuleRegistrationHostSubsystem>();
        _registrationRemovedSubscription      = host.subscribeModulePhase( ModulePhase::ObjectsDetached, SW_DELEGATE_METHOD( PhaseDelegate, &EditorModuleUnloadSubsystem::onModuleObjectsDetached, this ) );
        _moduleUnloadingSubscription          = host.subscribeModulePhase( ModulePhase::Unloading, SW_DELEGATE_METHOD( PhaseDelegate, &EditorModuleUnloadSubsystem::onModuleUnloading, this ) );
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
        EditorBuiltinSubsystems::syncExtensionRegistrations();
    }

    void EditorModuleUnloadSubsystem::onModuleUnloading( string_view /*moduleName*/ )
    {
        editor::getSubsystem<EditorDefaultObjectSubsystem>().clear();
    }
} // namespace sw::editor
