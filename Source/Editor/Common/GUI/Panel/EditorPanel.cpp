#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorPanel.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorDocumentPanelBase.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"

#include <imgui.h>

namespace sw::editor
{
    void EditorPanel::draw()
    {
        _bDrawing = SW_TRUE;
        if ( _bOpenedNotified == SW_FALSE )
        {
            _bOpenedNotified = SW_TRUE;
            onPanelOpened();
        }
        EditorChrome::setNextPanelSize( getInitialPanelSize() );
        EditorDocumentPanelBase* const pDocument = asDocumentPanel();
        if ( pDocument != nullptr )
            pDocument->syncDocumentDirty();

        // 미저장 표시는 파생의 getPanelFlags() 재정의와 무관하게 항상 붙는다.
        EditorPanelFlags panelFlags = getPanelFlags();
        if ( hasUnsavedDocument() )
            panelFlags |= EditorPanelFlags::UnsavedDocument;

        {
            const EditorChromeScope panel = EditorChrome::beginPanel( getPanelTitle(), getOpenFlagAddress(), panelFlags );
            _windowID                     = EditorChrome::getCurrentWindowID(); // 접힌 창도 창은 있다 — 포커스 창과 맞출 id
            absorbCloseButton();                                                // 접힌 창과 숨은 탭의 X 도 같은 확인을 거친다
            if ( panel )
            {
                _bWindowFocused     = ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows );
                _bContentDrawn      = SW_TRUE;
                _contentLineCount   = ImGui::GetContentRegionAvail().y / ImGui::GetTextLineHeightWithSpacing();
                _contentColumnCount = ImGui::GetContentRegionAvail().x / ImGui::CalcTextSize( "0" ).x;
                drawContent();
            }
            else
            {
                _bWindowFocused = SW_FALSE;
                _bContentDrawn  = SW_FALSE;
                onPanelCollapsed();
            }
        }

        if ( pDocument != nullptr )
            pDocument->flushDocumentInteraction(); // 끌기가 끝난 프레임에 그 구간을 한 단계로 기록한다
        // 창 밖에서 그린다 — 접힌 창은 내용을 그리지 않지만 확인은 떠야 한다.
        if ( pDocument != nullptr && pDocument->isCloseConfirmPending() )
            pDocument->drawCloseConfirm();

        _bDrawing = SW_FALSE;
        if ( _bClosedWhileDrawing )
        {
            _bClosedWhileDrawing = SW_FALSE;
            onPanelClosed(); // 그리기 중에 닫혔다 — 내용이 다 끝난 뒤에 자원을 놓는다
        }
    }

    bool EditorPanel::hasUnsavedDocument() const
    {
        const EditorDocumentPanelBase* const pDocument = asDocumentPanel();
        return pDocument != nullptr && pDocument->isDocumentDirty();
    }

    void EditorPanel::requestClose()
    {
        if ( _bOpen == false )
            return;
        EditorDocumentPanelBase* const pDocument = asDocumentPanel();
        if ( pDocument != nullptr && pDocument->beginCloseConfirmIfNeeded() )
            return;
        closeNow();
    }

    EditorPanelFlags EditorPanel::getPanelFlags() const
    {
        return EditorPanelFlags::None;
    }

    EditorTextExtent EditorPanel::getInitialPanelSize() const
    {
        constexpr EditorTextExtent kDefaultPanelSize = EditorTextExtent::ofText( 85.0f, 22.0f ); ///< 크기를 정하지 않은 도구 창이 내용 크기(폭 0)로 열리지 않게 하는 기본값
        return kDefaultPanelSize;
    }

    void EditorPanel::requestAnimationFrame()
    {
        editor::getSubsystem<EditorRenderViewSubsystem>().requestAnimationFrame();
    }

    bool EditorPanel::areSceneEditsAllowed()
    {
        return EditorPlaySessionSubsystem::getUIState().areSceneEditsAllowed();
    }
} // namespace sw::editor
