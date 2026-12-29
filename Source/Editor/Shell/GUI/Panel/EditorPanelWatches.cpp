/**
 * @file EditorPanelWatches.cpp
 * @brief 패널 매니저(`EditorPanelCollectionSubsystem`)의 자동화 감시 값입니다 — `Editor.PanelOpen` · `Editor.PanelDirty` · `Editor.EmptyStateIconShown` · `Editor.HasPanel`.
 * @details 감시 값 레지스트리(`Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 패널 id 를 정하는 전역 변수 `gv_editorWatchPanel` 은 `EditorWatchUtil.h` 에 있습니다.
 */
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanelBase.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorWatchUtil.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

namespace sw::editor
{
    namespace
    {
        /** @brief `-gv_editorWatchPanel` 의 패널이 열려 있으면 1 입니다. 그 id 의 패널이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetWatchedPanelOpen( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPanel* pPanel = EditorWatchUtil::findWatchedPanel();
            if ( pPanel == nullptr )
                return false;
            outValue = pPanel->isOpen() ? 1.0 : 0.0;
            return true;
        }

        /** @brief `-gv_editorWatchPanel` 의 패널 문서에 저장하지 않은 편집이 있으면 1 입니다. 그 id 의 패널이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetWatchedPanelDirty( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPanel* pPanel = EditorWatchUtil::findWatchedPanel();
            if ( pPanel == nullptr )
                return false;
            outValue = pPanel->hasUnsavedDocument() ? 1.0 : 0.0;
            return true;
        }

        /** @brief `-gv_editorWatchPanel` 의 패널이 큰 아이콘을 곁들인 빈 상태 안내를 이번 프레임이나 지난 프레임에 그렸으면 1 입니다. 그 id 의 패널이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetWatchedEmptyStateIconShown( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPanel* pPanel = EditorWatchUtil::findWatchedPanel();
            if ( pPanel == nullptr )
                return false;
            outValue = EditorWidgets::wasEmptyStateIconDrawnRecently( pPanel->getWindowID() ) ? 1.0 : 0.0;
            return true;
        }

        /** @brief `-gv_editorWatchPanel` 의 문서 패널이 마지막 편집 알림에서 문서 글을 만든 시간(us)입니다. 문서 패널이 아니면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetWatchedDocumentCapture( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const EditorPanel*             pPanel    = EditorWatchUtil::findWatchedPanel();
            const EditorDocumentPanelBase* pDocument = pPanel != nullptr ? pPanel->asDocumentPanel() : nullptr;
            if ( pDocument == nullptr )
                return false;
            outValue = static_cast<float64>( pDocument->getLastCaptureMicroseconds() );
            return true;
        }

        /**
         * @brief 패널 id(`key`)의 패널을 패널 매니저가 가지면 1, 아니면 0 입니다. 등록 목록이 DLL 마다 갈라지면 그 이미지의 패널이 0 이 됩니다.
         * @details 패널 수를 숫자 하나로 박으면 패널을 더할 때마다 시나리오를 손으로 고쳐야 한다. 이미지마다 대표 패널의 id 로 묻는다.
         */
        [[nodiscard]] bool tryGetPanelExists( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const EditorPanelCollectionSubsystem* const pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
            if ( pPanels == nullptr )
            {
                outValue.setText( "no editor context" );
                return false;
            }
            outValue.setNumber( ContainerUtil::containsIf( pPanels->getPanels(), [&query]( const EditorPanelCollectionSubsystem::Entry& entry )
            { return string_view{ entry._id } == query._key; } ) );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( editorWatchedPanelOpen, "Editor.PanelOpen", "1 when the panel named by gv_editorWatchPanel is open", &tryGetWatchedPanelOpen, Simulation );
    SW_AUTOMATION_WATCH( editorWatchedPanelDirty, "Editor.PanelDirty", "1 when the document of the panel named by gv_editorWatchPanel has unsaved edits", &tryGetWatchedPanelDirty, Simulation );
    SW_AUTOMATION_WATCH( editorEmptyStateIconShown, "Editor.EmptyStateIconShown", "1 when the panel named by gv_editorWatchPanel drew its empty-state hint with the large icon this or last frame",
                         &tryGetWatchedEmptyStateIconShown, Simulation );
    SW_AUTOMATION_WATCH( editorDocumentCaptureUs, "Editor.DocumentCaptureUs", "Microseconds the document panel named by gv_editorWatchPanel spent serializing its document on the last edit (undo diff threshold)",
                         &tryGetWatchedDocumentCapture, Simulation );
    SW_AUTOMATION_QUERY_WATCH( editorHasPanel, "Editor.HasPanel", "1 when the panel manager holds a panel whose id is the key, else 0", &tryGetPanelExists, false, true, Simulation );
} // namespace sw::editor
