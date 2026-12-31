#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorPanel.h"

#include "Editor/Base/Workspace/Asset/EditorAssetType.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanelBase.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    void EditorPanel::draw( FrameTimeBudget* pRefreshBudget )
    {
        _bDrawing = SW_TRUE;
        if ( _bOpenedNotified == SW_FALSE )
        {
            _bOpenedNotified = SW_TRUE;
            onPanelOpened();
        }
        EditorChrome::setNextPanelSize( _initialSize );
        EditorDocumentPanelBase* const pDocument = asDocumentPanel();
        if ( pDocument != nullptr )
            pDocument->syncDocumentDirty();

        EditorPanelFlags panelFlags = EditorPanelFlags::None;
        if ( hasUnsavedDocument() )
            panelFlags |= EditorPanelFlags::UnsavedDocument;
        const bool bRefreshSpent = pRefreshBudget != nullptr && pRefreshBudget->isExhausted();
        const bool bKeepsDrawing = canDeferRefresh() && _bContentDrawn == SW_TRUE;
        const bool bMayKeep      = bRefreshSpent && bKeepsDrawing;
        if ( bMayKeep && EditorChrome::canKeepPanelContent( _windowID ) )
            panelFlags |= EditorPanelFlags::KeepContent;

        {
            bool                     bOpen = isOpen(); // ImGui 가 X 로 내리는 값을 받는 지역 값이다(비트 필드는 주소가 없다)
            const ScopedEditorChrome panel = EditorChrome::beginPanel( getPanelTitle(), &bOpen, panelFlags );
            _bOpen                         = bOpen ? SW_TRUE : SW_FALSE;
            _windowID                      = EditorChrome::getCurrentWindowID(); // 접힌 창도 창은 있다 — 포커스 창과 맞출 id
            absorbCloseButton();                                                 // 접힌 창과 숨은 탭의 X 도 같은 확인을 거친다
            if ( panel )
            {
                _bWindowFocused     = ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows );
                _bContentDrawn      = SW_TRUE;
                _contentLineCount   = ImGui::GetContentRegionAvail().y / ImGui::GetTextLineHeightWithSpacing();
                _contentColumnCount = ImGui::GetContentRegionAvail().x / ImGui::CalcTextSize( "0" ).x;
                if ( pRefreshBudget != nullptr )
                    pRefreshBudget->start();
                drawContent();
                if ( pRefreshBudget != nullptr )
                    pRefreshBudget->stop();
            }
            else if ( panel.isContentKept() == false ) // 지난 그림을 낸 패널은 접힌 것이 아니다 — 포커스 · 줄 수는 지난 값이 그대로 맞다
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

    void EditorPanel::drawEmptyState( const utf8* pText ) const
    {
        (void)EditorWidgets::drawEmptyState( EditorPanelTitles::findIcon( getPanelTitle() ), pText, nullptr ); // 단추가 없어 눌림도 없다
    }

    bool EditorPanel::hasUnsavedDocument() const
    {
        const EditorDocumentPanelBase* const pDocument = asDocumentPanel();
        return pDocument != nullptr && pDocument->isDocumentDirty();
    }

    void EditorPanel::requestClose()
    {
        if ( _bOpen == SW_FALSE )
            return;
        EditorDocumentPanelBase* const pDocument = asDocumentPanel();
        if ( pDocument != nullptr && pDocument->beginCloseConfirmIfNeeded() )
            return;
        closeNow();
    }

    EditorAssetType EditorPanel::getDocumentType() const
    {
        return EditorAssetType{};
    }

    void EditorPanel::requestAnimationFrame()
    {
        editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().requestAnimationFrame();
    }

    void EditorPanel::drawPreparingContent()
    {
        EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "ReadingDocument" ) );
        editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().requestPreparationFrame();
    }

    bool EditorPanel::allowsSceneEdits()
    {
        return EditorPlaySessionSubsystem::getUIState().allowsSceneEdits();
    }
} // namespace sw::editor
