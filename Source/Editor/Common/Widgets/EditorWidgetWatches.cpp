/**
 * @file EditorWidgetWatches.cpp
 * @brief 공용 위젯의 자동화 감시 값입니다 — `Editor.NoSearchResultHintShown` · `Editor.EmptyStateIconShown` · `Editor.AssetKindIconShown` · `Editor.GraphNodeCount` 와 그래프 캔버스의 보기 도구 값.
 * @details 감시 값 레지스트리(`Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchState.h` 에 있습니다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorWidgetStateSubsystem.h"

namespace sw::editor
{
    namespace
    {
        [[nodiscard]] bool tryGetNoSearchResultHintShown( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = EditorWidgets::wasFilteredNoResultHintDrawnRecently() ? 1.0 : 0.0;
            return true;
        }

        [[nodiscard]] bool tryGetEmptyStateIconShown( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = EditorWidgets::wasEmptyStateIconDrawnRecently() ? 1.0 : 0.0;
            return true;
        }

        [[nodiscard]] bool tryGetAssetKindIconShown( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = EditorWidgets::wasAssetKindIconDrawnRecently() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 가장 최근에 그린 노드 그래프 캔버스의 기록 @p kField 입니다. 대화 그래프, 애니메이션 그래프, 확장의 그래프 문서 패널이 해당합니다. */
        template <auto kField>
        [[nodiscard]] bool tryGetGraphRecord( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( getInEditorScope<EditorWidgetStateSubsystem>().getGraphDrawnRecord().*kField );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( editorNoSearchResultHintShown, "Editor.NoSearchResultHintShown", "1 when a panel drew its zero-results hint for a search this or last frame",
                         &tryGetNoSearchResultHintShown, Simulation );
    SW_AUTOMATION_WATCH( editorEmptyStateIconShown, "Editor.EmptyStateIconShown", "1 when a panel drew its empty-state hint with the large icon this or last frame",
                         &tryGetEmptyStateIconShown, Simulation );
    SW_AUTOMATION_WATCH( editorAssetKindIconShown, "Editor.AssetKindIconShown", "1 when an asset path field drew the kind icon of its asset this or last frame", &tryGetAssetKindIconShown,
                         Simulation );
    SW_AUTOMATION_WATCH( editorGraphNodeCount, "Editor.GraphNodeCount", "Nodes of the node graph canvas drawn most recently (dialogue, animation, extension graphs)",
                         &tryGetGraphRecord<&EditorGraphDrawnRecord::_nodeCount>, Simulation );
    SW_AUTOMATION_WATCH( editorGraphAutoLinkCount, "Editor.GraphAutoLinkCount", "Links the node graph canvas made from a pin dragged to empty space to the node picked there (running total)",
                         &tryGetGraphRecord<&EditorGraphDrawnRecord::_autoLinkCount>, Simulation );
    SW_AUTOMATION_WATCH( editorGraphAlignedNodeCount, "Editor.GraphAlignedNodeCount", "Nodes the last Align command of a node graph canvas moved (0 when too few were selected)",
                         &tryGetGraphRecord<&EditorGraphDrawnRecord::_alignedNodeCount>, Simulation );
    SW_AUTOMATION_WATCH( editorGraphCommentCount, "Editor.GraphCommentCount", "Comment boxes of the node graph canvas drawn most recently", &tryGetGraphRecord<&EditorGraphDrawnRecord::_commentCount>, Simulation );
    SW_AUTOMATION_WATCH( editorGraphMinimapShown, "Editor.GraphMinimapShown", "1 when the node graph canvas drawn most recently showed its minimap", &tryGetGraphRecord<&EditorGraphDrawnRecord::_bMinimapShown>, Simulation );
} // namespace sw::editor
