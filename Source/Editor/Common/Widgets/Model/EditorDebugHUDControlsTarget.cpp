// EditorDebugHUDControls 의 Model 반쪽(ImGui 없음): HUD 서브시스템을 에디터 · 호스트 범위에서 찾는다. 그리기는 `EditorDebugHUDControls.cpp`(View)다.
#include "pch.h"

#include "DevTools/Client/DebugHUD/DebugHUDSubsystem.h"

#include "Editor/Common/Widgets/EditorDebugHUDControls.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

namespace sw::editor
{
    DebugHUDSubsystem* EditorDebugHUDControls::findTarget()
    {
        return editor::findSubsystem<DebugHUDSubsystem>();
    }
} // namespace sw::editor
