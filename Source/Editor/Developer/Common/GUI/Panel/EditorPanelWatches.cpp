/**
 * @file EditorPanelWatches.cpp
 * @brief 패널 매니저(`EditorPanelRegistrySubsystem`)의 자동화 감시 값입니다 — 열림 · 저장 안 한 편집 · 그리기 시간(`Editor.PanelOpen` · `Editor.PanelDrawUs` …).
 * @details 패널 id 를 정하는 전역 변수 `gv_editorWatchPanel` 은 `EditorWatchState.h` 에 있습니다. 패널 시간 재기는 이 파일의 프레임 단계가 그 변수를 보고 켠다
 *          (패널 매니저는 개발 모듈의 변수를 읽지 않는다).
 */
#include "pch.h"

#include "Core/Foundation/Constants.h"

#include "Editor/Common/GUI/Panel/EditorDocumentPanelBase.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/View/EditorFrameStepRegistration.h"
#include "Editor/Developer/EditorWatchState.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"

namespace sw::editor
{
    namespace
    {
        /** @brief `-gv_editorWatchPanel` 의 패널이 열려 있으면 1 입니다. 그 id 의 패널이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool readWatchedPanelOpen( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const bool bEditorActive = isWatchEditorActive( __func__ );
            if ( bEditorActive == false )
                return false;
            const EditorPanel* pPanel = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanelByID( gv_editorWatchPanel.get() );
            if ( pPanel == nullptr )
                return false;
            outValue = pPanel->isOpen() ? 1.0 : 0.0;
            return true;
        }

        /** @brief `-gv_editorWatchPanel` 의 패널 문서에 저장하지 않은 편집이 있으면 1 입니다. 그 id 의 패널이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool readWatchedPanelDirty( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const bool bEditorActive = isWatchEditorActive( __func__ );
            if ( bEditorActive == false )
                return false;
            const EditorPanel* pPanel = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanelByID( gv_editorWatchPanel.get() );
            if ( pPanel == nullptr )
                return false;
            outValue = pPanel->hasUnsavedDocument() ? 1.0 : 0.0;
            return true;
        }

        /** @brief `-gv_editorWatchPanel` 의 문서 패널이 마지막 편집 알림에서 문서 글을 만든 시간(us)입니다. 문서 패널이 아니면 값을 내지 않습니다. */
        [[nodiscard]] bool readWatchedDocumentCapture( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const bool bEditorActive = isWatchEditorActive( __func__ );
            if ( bEditorActive == false )
                return false;
            const EditorPanel*             pPanel    = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanelByID( gv_editorWatchPanel.get() );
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
        [[nodiscard]] bool readHasPanel( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const bool bEditorActive = editor::isEditorShellActive();
            if ( bEditorActive == false )
            {
                outValue.setText( "no editor context" );
                return false;
            }
            bool bFound = false;
            for ( const EditorPanelEntry& entry : editor::getSubsystem<EditorPanelRegistrySubsystem>().getPanels() )
            {
                if ( string_view{ entry._id } == query._key )
                {
                    bFound = true;
                    break;
                }
            }
            outValue.setNumber( bFound ? 1.0 : 0.0 );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( editorWatchedPanelOpen, "Editor.PanelOpen", "1 when the panel named by gv_editorWatchPanel is open", &readWatchedPanelOpen, Simulation );
    SW_AUTOMATION_WATCH( editorWatchedPanelDirty, "Editor.PanelDirty", "1 when the document of the panel named by gv_editorWatchPanel has unsaved edits", &readWatchedPanelDirty, Simulation );
    SW_AUTOMATION_WATCH( editorDocumentCaptureUs, "Editor.DocumentCaptureUs", "Microseconds the document panel named by gv_editorWatchPanel spent serializing its document on the last edit (undo diff threshold)",
                         &readWatchedDocumentCapture, Simulation );
    SW_AUTOMATION_QUERY_WATCH( editorHasPanel, "Editor.HasPanel", "1 when the panel manager holds a panel whose id is the key, else 0", &readHasPanel, false, true, Simulation );
} // namespace sw::editor

namespace sw::editor
{
    namespace
    {
        struct EditorPanelTimeWatchInternal
        {
            /** @brief 감시 값이 읽는 칸입니다 — `-gv_editorWatchPanel` 패널의 마지막 그리기 · 모으기 시간과 건너뛴 모으기 수. */
            enum class PanelTimeField : uint8
            {
                DrawMicroseconds,
                GatherMicroseconds,
                SkippedGatherCount,
            };

            /** @brief 감시 대상 패널이 있는 동안 패널 매니저가 시간을 재게 한다. 패널 뒤 단계라 켠 다음 프레임부터 잰다. */
            static void syncDrawTimed()
            {
                EditorPanelRegistrySubsystem* const pPanels = EditorPanelRegistrySubsystem::findInEditorScope();
                if ( pPanels != nullptr )
                    pPanels->setDrawTimed( gv_editorWatchPanel.get().empty() == false );
            }

            /** @brief 감시 대상 패널(`-gv_editorWatchPanel`)의 칸 @p kField 를 읽습니다. 에디터 · 패널이 없거나 재지 않았으면 값이 없다. */
            template <PanelTimeField kField>
            [[nodiscard]] static bool readWatchedPanel( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorPanelRegistrySubsystem* const pPanels = EditorPanelRegistrySubsystem::findInEditorScope();
                uint64                                    drawNanos{ 0 };
                uint64                                    gatherNanos{ 0 };
                uint64                                    skippedCount{ 0 };
                if ( pPanels == nullptr || pPanels->findPanelTimes( gv_editorWatchPanel.get(), drawNanos, gatherNanos, skippedCount ) == false )
                    return false;
                const uint64 nanosPerMicro = static_cast<uint64>( constant::time::kNanosecondsPerMicrosecond );
                if constexpr ( kField == PanelTimeField::DrawMicroseconds )
                    outValue = static_cast<float64>( drawNanos / nanosPerMicro );
                else if constexpr ( kField == PanelTimeField::GatherMicroseconds )
                    outValue = static_cast<float64>( gatherNanos / nanosPerMicro );
                else
                    outValue = static_cast<float64>( skippedCount );
                return true;
            }

            [[nodiscard]] static bool readPanelCreate( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorPanelRegistrySubsystem* const pPanels = EditorPanelRegistrySubsystem::findInEditorScope();
                if ( pPanels == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanels->getLastPanelCreateNanoseconds() ) / static_cast<float64>( constant::time::kNanosecondsPerMillisecond );
                return true;
            }

            [[nodiscard]] static bool readPanelsDraw( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorPanelRegistrySubsystem* const pPanels = EditorPanelRegistrySubsystem::findInEditorScope();
                if ( pPanels == nullptr || gv_editorWatchPanel.get().empty() )
                    return false;
                outValue = static_cast<float64>( pPanels->getLastPanelsDrawNanoseconds() / static_cast<uint64>( constant::time::kNanosecondsPerMicrosecond ) );
                return true;
            }
        };
    } // namespace

    SW_EDITOR_FRAME_STEP( WatchedPanelTiming, "watchedPanelTiming", ::sw::editor::EditorFrameStepOrder::kSelfTest, &EditorPanelTimeWatchInternal::syncDrawTimed );

    SW_AUTOMATION_WATCH( editorPanelDrawUs, "Editor.PanelDrawUs", "Microseconds the panel named by gv_editorWatchPanel took to draw last frame (gather included)",
                         &EditorPanelTimeWatchInternal::readWatchedPanel<EditorPanelTimeWatchInternal::PanelTimeField::DrawMicroseconds>, Simulation );
    SW_AUTOMATION_WATCH( editorPanelGatherUs, "Editor.PanelGatherUs", "Microseconds the panel named by gv_editorWatchPanel spent in gather last frame (0 when it does not gather through gatherViewState)",
                         &EditorPanelTimeWatchInternal::readWatchedPanel<EditorPanelTimeWatchInternal::PanelTimeField::GatherMicroseconds>, Simulation );
    SW_AUTOMATION_WATCH( editorGatherSkipCount, "Editor.GatherSkipCount", "Gathers the panel named by gv_editorWatchPanel skipped because its view model generation did not change",
                         &EditorPanelTimeWatchInternal::readWatchedPanel<EditorPanelTimeWatchInternal::PanelTimeField::SkippedGatherCount>, Simulation );
    SW_AUTOMATION_WATCH( editorPanelCreateMs, "Editor.PanelCreateMs", "Milliseconds the editor spent creating every registered panel (closed ones included) the last time it synced the panel list",
                         &EditorPanelTimeWatchInternal::readPanelCreate, Simulation );
    SW_AUTOMATION_WATCH( editorPanelsDrawUs, "Editor.PanelsDrawUs", "Microseconds every open editor panel took to draw last frame (measured while gv_editorWatchPanel is set)",
                         &EditorPanelTimeWatchInternal::readPanelsDraw, Simulation );
} // namespace sw::editor
