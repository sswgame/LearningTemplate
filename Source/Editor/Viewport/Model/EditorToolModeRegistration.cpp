#include "pch.h"

#include "Editor/Viewport/Model/EditorToolModeRegistration.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"

namespace sw::editor
{
    void EditorToolModeRegistration::activate( string_view modeID )
    {
        EditorSubsystem::getInEditorScope<EditorViewportToolSubsystem>().requestMode( modeID );
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorToolModeRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )
} // namespace sw::editor
