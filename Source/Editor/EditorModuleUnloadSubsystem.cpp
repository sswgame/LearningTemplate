#include "pch.h"

#include "Editor/EditorModuleUnloadSubsystem.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/EditorExtensionRegistration.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/EditorExtensionHostSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorDefaultObjectSubsystem.h"
#include "Editor/Panels/Level/Inspector/Model/ComponentInspectorSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Popup/EditorPopupSubsystem.h"
#include "Editor/Shell/Input/EditorCommandGUI.h"
#include "Editor/Shell/Input/EditorInputActionSubsystem.h"
#include "Editor/Shell/Widget/PropertyGrid/PropertyDrawerSubsystem.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"

namespace sw::editor
{
    span<const utf8* const> EditorModuleUnloadSubsystem::getSubsystemDependencies() const
    {
        // 아래 동기화가 부르는 서브시스템 모두와 기본값 인스턴스 저장소다 — 명령 GUI 동기화는 명령 등록부 · 입력 맵을 쓴다. 현지화는 찾아 쓰는 선택이라 뺀다.
        static constexpr const utf8* kArrDependency[] = { EditorExtensionHostSubsystem::kSubsystemName, EditorPanelCollectionSubsystem::kSubsystemName, EditorPopupSubsystem::kSubsystemName,
                                                          ComponentInspectorSubsystem::kSubsystemName, PropertyDrawerSubsystem::kSubsystemName, EditorCommandSubsystem::kSubsystemName,
                                                          EditorInputActionSubsystem::kSubsystemName, EditorDefaultObjectSubsystem::kSubsystemName };
        return kArrDependency;
    }

    void EditorModuleUnloadSubsystem::syncExtensionRegistrations()
    {
        // 확장 모듈이 올린 현지화 프로젝트(`LocalizationModuleProject`)를 붙인다 — 확장은 에디터 범위가 선 뒤에 올라오고 내려가므로 기동 순서에 기대지 않고 프레임 앞마다 맞춘다.
        // 등록 번호가 같으면 아무것도 하지 않는다. 못 올린 프로젝트는 그 읽기가 이유를 남겼다(프레임마다 되풀이하지 않는다).
        if ( LocalizationSubsystem* const pLocalization = editor::EditorSubsystem::findSubsystem<LocalizationSubsystem>() )
            (void)pLocalization->syncModuleProjects();
        editor::EditorSubsystem::getSubsystem<EditorExtensionHostSubsystem>().syncWithRegistry(); // 패널이 그리기 전에 찾을 수 있게 먼저
        editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().syncWithRegistry();
        editor::EditorSubsystem::getSubsystem<EditorPopupSubsystem>().syncWithRegistry();
        editor::EditorSubsystem::getSubsystem<ComponentInspectorSubsystem>().syncWithRegistry();
        editor::EditorSubsystem::getSubsystem<PropertyDrawerSubsystem>().syncWithRegistry();
        EditorCommandGUI::syncWithRegistry();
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
        syncExtensionRegistrations();
    }

    void EditorModuleUnloadSubsystem::onModuleUnloading( string_view /*moduleName*/ )
    {
        editor::EditorSubsystem::getSubsystem<EditorDefaultObjectSubsystem>().clear();
    }

    SW_EDITOR_SUBSYSTEM( EditorModuleUnloadSubsystem );
} // namespace sw::editor
