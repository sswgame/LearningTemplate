#include "pch.h"

#include "Editor/EditorModuleUnloadSubsystem.h"

#include "Editor/Base/EditorExtensionRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Scene/EditorDefaultObjectSubsystem.h"
#include "Editor/EditorBuiltinSubsystems.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"

namespace sw::editor
{
    span<const utf8* const> EditorModuleUnloadSubsystem::getSubsystemDependencies() const
    {
        return EditorBuiltinSubsystems::getModuleUnloadDependencies(); // 목록은 동기화 함수 곁에 둔다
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
        ModuleRegistrationHostSubsystem& host = editor::EditorSubsystem::getSubsystem<ModuleRegistrationHostSubsystem>();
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
        editor::EditorSubsystem::getSubsystem<EditorDefaultObjectSubsystem>().clear();
    }
} // namespace sw::editor
