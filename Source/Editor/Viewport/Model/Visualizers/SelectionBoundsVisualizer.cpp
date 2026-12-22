/**
 * @file SelectionBoundsVisualizer.cpp
 * @brief 고른 오브젝트를 화면에서 알아보게 그 경계 상자를 선 도형 값으로 모읍니다(Godot 의 선택 상자). 그리기는 `EditorViewportVisualizer::drawAll`.
 */
#include "pch.h"

#include "Editor/Viewport/Model/Visualizers/SelectionBoundsVisualizer.h"

#include "Core/Math/AABB.h"
#include "Core/Math/MatrixMath.h"

#include "Editor/Common/EditorProfileScope.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw::editor
{
    namespace
    {
        struct SelectionBoundsVisualizerInternal
        {
            /** @brief 선택 상자의 그리기 기록입니다. 에디터 범위의 상태 저장소가 소유한다. */
            struct DrawState
            {
                uint32              _drawnBoxCount{ 0 };   ///< 지난 프레임에 그린 선택 상자 수(감시 값 `Editor.SelectionOutlineBoxes`)
                uint64              _hoveredObjectID{ 0 }; ///< 호버 중인 오브젝트(0 이면 없음)
                vector<GameObject*> _listSelected;         ///< 프레임마다 채우는 선택 목록(저장 공간을 다시 쓴다)
            };

            static DrawState& getDrawState() { return getEditorState<DrawState>(); }

            static void gather( const EditorViewportVisualizerArgs& /*args*/, EditorVisualizerDrawList& outDrawList )
            {
                SW_EDITOR_PROFILE_SCOPE( "GT.Editor.sceneView.selectionBoundsGather" );
                DrawState& drawState              = getDrawState();
                drawState._drawnBoxCount          = 0;
                vector<GameObject*>& listSelected = drawState._listSelected;
                listSelected.clear();
                const EditorSelectionSubsystem& selection = editor::getMainSceneSelection();
                selection.getSelectedObjects( listSelected );
                // 주황(유니티 선택 외곽선 색) — 테마 강조색은 파랑 계열이라 격자 · 카메라 프러스텀과 섞인다.
                EditorVisualizerLine selected{};
                selected._thickness = 2.0f;
                selected._colorRole = EditorVisualizerColorRole::SelectionOutline;
                AABB restBox{}; // 상한을 넘은 선택을 감싸는 상자
                bool bHasRest{ false };
                for ( const GameObject* pObject : listSelected )
                {
                    AABB       box{};
                    const bool bNoObjectBox = pObject == nullptr || pObject->isRenderHidden() || pObject->getWorldBox( box ) == false;
                    if ( bNoObjectBox )
                        continue;
                    if ( drawState._drawnBoxCount < EditorVisualizerDrawList::kMaxDrawnSelectionCount )
                    {
                        outDrawList.addBox( box, selected );
                        ++drawState._drawnBoxCount;
                        continue;
                    }
                    restBox  = bHasRest ? restBox.unionWith( box ) : box;
                    bHasRest = true;
                }
                if ( bHasRest )
                    outDrawList.addBox( restBox, selected );
                // 호버는 선택보다 약하게 — 테마의 호버 색 · 얇은 선. 이미 고른 오브젝트는 건너뛴다(선택 상자가 이미 있다).
                const uint64 hoveredID = drawState._hoveredObjectID;
                if ( hoveredID == 0 )
                    return;
                const GameObjectManager* pManager = editor::getActiveObjectManager();
                const GameObject*        pHovered = pManager != nullptr ? pManager->findGameObjectByID( hoveredID ) : nullptr;
                AABB                     box{};
                const bool               bNoHoverBox = pHovered == nullptr || selection.hasObject( pHovered );
                if ( bNoHoverBox || pHovered->getWorldBox( box ) == false )
                    return;
                EditorVisualizerLine hovered{};
                hovered._thickness = 1.0f;
                hovered._colorRole = EditorVisualizerColorRole::Hover;
                outDrawList.addBox( box, hovered );
            }
        };
    } // namespace

    void SelectionBoundsVisualizer::setHoveredObjectID( uint64 objectID )
    {
        SelectionBoundsVisualizerInternal::getDrawState()._hoveredObjectID = objectID;
    }

    uint64 SelectionBoundsVisualizer::getHoveredObjectID()
    {
        return SelectionBoundsVisualizerInternal::getDrawState()._hoveredObjectID;
    }

    uint32 SelectionBoundsVisualizer::getDrawnBoxCount()
    {
        return SelectionBoundsVisualizerInternal::getDrawState()._drawnBoxCount;
    }

    SW_EDITOR_VISUALIZER_GATHER( SelectionBounds, "selection_bounds", 40, SW_EDITOR_ICON_NAME( "Cube" ), SW_LOCKEYREF( "EdVisualizer", "SelectionBoundsLabel" ),
                                 SW_LOCKEYREF( "EdVisualizer", "SelectionBoundsTip" ), true, &SelectionBoundsVisualizerInternal::gather );
} // namespace sw::editor
