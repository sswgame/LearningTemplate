/**
 * @file EditorWidgetWatches.cpp
 * @brief 공용 위젯의 자동화 감시 값입니다 — `Editor.NoSearchResultHintShown` · `Editor.GraphNodeCount` 와 그래프 캔버스의 보기 도구 값.
 * @details 감시 값 레지스트리(`Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchState.h` 에 있습니다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

namespace sw::editor
{
    namespace
    {
        [[nodiscard]] bool tryGetNoSearchResultHintShown( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = EditorWidgets::wasFilteredNoResultHintDrawnRecently() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 가장 최근에 그린 노드 그래프 캔버스의 노드 수입니다. 대화 그래프, 애니메이션 그래프, 확장의 그래프 문서 패널이 해당합니다. */
        [[nodiscard]] bool tryGetGraphNodeCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( EditorNodeGraph::getDrawnState()._nodeCount );
            return true;
        }

        [[nodiscard]] bool tryGetGraphAutoLinkCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( EditorNodeGraph::getDrawnState()._autoLinkCount );
            return true;
        }

        [[nodiscard]] bool tryGetGraphAlignedNodeCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( EditorNodeGraph::getDrawnState()._alignedNodeCount );
            return true;
        }

        [[nodiscard]] bool tryGetGraphCommentCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( EditorNodeGraph::getDrawnState()._commentCount );
            return true;
        }

        [[nodiscard]] bool tryGetGraphMinimapShown( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = EditorNodeGraph::getDrawnState()._bMinimapShown ? 1.0 : 0.0;
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( editorNoSearchResultHintShown, "Editor.NoSearchResultHintShown", "1 when a panel drew its zero-results hint for a search this or last frame",
                         &tryGetNoSearchResultHintShown, Simulation );
    SW_AUTOMATION_WATCH( editorGraphNodeCount, "Editor.GraphNodeCount", "Nodes of the node graph canvas drawn most recently (dialogue, animation, extension graphs)",
                         &tryGetGraphNodeCount, Simulation );
    SW_AUTOMATION_WATCH( editorGraphAutoLinkCount, "Editor.GraphAutoLinkCount", "Links the node graph canvas made from a pin dragged to empty space to the node picked there (running total)",
                         &tryGetGraphAutoLinkCount, Simulation );
    SW_AUTOMATION_WATCH( editorGraphAlignedNodeCount, "Editor.GraphAlignedNodeCount", "Nodes the last Align command of a node graph canvas moved (0 when too few were selected)",
                         &tryGetGraphAlignedNodeCount, Simulation );
    SW_AUTOMATION_WATCH( editorGraphCommentCount, "Editor.GraphCommentCount", "Comment boxes of the node graph canvas drawn most recently", &tryGetGraphCommentCount, Simulation );
    SW_AUTOMATION_WATCH( editorGraphMinimapShown, "Editor.GraphMinimapShown", "1 when the node graph canvas drawn most recently showed its minimap", &tryGetGraphMinimapShown, Simulation );
} // namespace sw::editor
