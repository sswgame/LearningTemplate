#include "pch.h"

#include "Editor/EditorModuleUnloadSubsystem.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/EditorExtensionRegistration.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Popup/EditorPopupSubsystem.h"
#include "Editor/Common/Input/EditorInputActionSubsystem.h"
#include "Editor/Common/Widgets/PropertyGrid/PropertyDrawerSubsystem.h"
#include "Editor/Common/Workspace/EditorDefaultObjectSubsystem.h"
#include "Editor/Common/Workspace/EditorExtensionHostSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/EditorBuiltinSubsystems.h"
#include "Editor/Panels/Inspector/Model/InspectorComponentSubsystem.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"

namespace sw::editor
{
    span<const utf8* const> EditorModuleUnloadSubsystem::getSubsystemDependencies() const
    {
        // 모듈을 내릴 때 도는 동기화(`EditorBuiltinSubsystems::syncExtensionRegistrations`)가 부르는 서브시스템 모두다 — 명령 GUI 동기화는 명령 등록부 · 입력 맵 · 상태 저장소를 쓴다.
        static constexpr const utf8* kArrDependency[] = { EditorPanelRegistrySubsystem::kSubsystemName, EditorPopupSubsystem::kSubsystemName, InspectorComponentSubsystem::kSubsystemName,
                                                          PropertyDrawerSubsystem::kSubsystemName, EditorDefaultObjectSubsystem::kSubsystemName, EditorExtensionHostSubsystem::kSubsystemName,
                                                          EditorCommandSubsystem::kSubsystemName, EditorInputActionSubsystem::kSubsystemName, EditorStateSubsystem::kSubsystemName };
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
