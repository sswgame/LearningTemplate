/**
 * @file SelectionBoundsVisualizer.cpp
 * @brief 고른 오브젝트를 화면에서 알아보게 그 경계 상자를 선 도형 값으로 모읍니다(Godot 의 선택 상자). 그리기는 `EditorViewportVisualizer::drawAll`.
 */
#include "pch.h"

#include "Editor/Viewport/Model/Visualizers/SelectionBoundsVisualizer.h"

#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorUndoHistorySubsystem.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"

#include "Engine/Base/FrameTimeBudget.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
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
                uint32               _drawnBoxCount{ 0 };   ///< 지난 프레임에 그린 선택 상자 수(감시 값 `Editor.SelectionOutlineBoxes`)
                uint64               _hoveredObjectID{ 0 }; ///< 호버 중인 오브젝트(0 이면 없음)
                SelectionBoundsSweep _sweep{};
            };

            static DrawState& getDrawState() { return getEditorState<DrawState>(); }

            static void gather( const EditorViewportVisualizerArgs& /*args*/, EditorVisualizerDrawList& outDrawList )
            {
                DrawState& drawState                      = getDrawState();
                drawState._drawnBoxCount                  = 0;
                const EditorSelectionSubsystem& selection = editor::getMainSceneSelection();
                drawState._sweep.update( selection, EditorPlaySessionSubsystem::getUIState().isPlaying() );
                // 주황(유니티 선택 외곽선 색) — 테마 강조색은 파랑 계열이라 격자 · 카메라 프러스텀과 섞인다.
                EditorVisualizerLine selected{};
                selected._thickness                               = 2.0f;
                selected._colorRole                               = EditorVisualizerColorRole::SelectionOutline;
                GameObjectManager*              pSelectionManager = selection.findObjectManager(); // 선택의 씬(미리보기 창이면 그 씬)
                const vector<GameObjectHandle>& listDrawn         = drawState._sweep.getDrawnHandles();
                for ( size_t index = 0; index < listDrawn.size(); ++index )
                {
                    const GameObject* pObject = EditorSelectionSubsystem::resolveIn( pSelectionManager, listDrawn[index] );
                    if ( pObject == nullptr || pObject->isRenderHidden() )
                        continue;
                    outDrawList.addBox( drawState._sweep.getDrawnBoxes()[index], selected );
                    ++drawState._drawnBoxCount;
                }
                const AABB* const pRestBox = drawState._sweep.findRestBox();
                if ( pRestBox != nullptr )
                    outDrawList.addBox( *pRestBox, selected );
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

    void SelectionBoundsSweep::update( const EditorSelectionSubsystem& selection, bool bScenePlaying )
    {
        const vector<GameObjectHandle>& listHandle = selection.getSelectedHandles();
        GameObjectManager*              pManager   = selection.findObjectManager();
        // 되돌리기 기록 세대는 트랜스폼이 그대로인 편집 · 되돌리기(메시 · 콜라이더 크기)도 그 프레임에 모으게 한다. 씬이 없으면 요약이 0 이라 늘 처음부터다.
        const EditorUndoHistorySubsystem* const pHistory            = editor::findSubsystem<EditorUndoHistorySubsystem>();
        const uint64                            historyGeneration   = pHistory != nullptr ? pHistory->getSnapshot()._generation : 0;
        const uint64                            membershipDigest    = pManager != nullptr ? Hasher{}.add( selection.getRevision() ).add( pManager->getStructureGeneration() ).add( historyGeneration ).finish() : 0;
        const uint64                            transformGeneration = pManager != nullptr ? pManager->getTransformHierarchy().getGeneration() : 0;
        const bool                              bEdited             = bScenePlaying == false && transformGeneration != _transformGeneration; // 편집(기즈모 · 인스펙터 · 되돌리기)은 그 프레임에
        const bool                              bChanged            = membershipDigest == 0 || membershipDigest != _membershipDigest || bEdited;
        if ( bChanged )
        {
            _membershipDigest    = membershipDigest;
            _transformGeneration = transformGeneration;
            restart();
        }
        const size_t count        = listHandle.size();
        const size_t updateCursor = _cursor;
        const uint32 limit        = FrameCountLimit::fromCount( kObjectsPerUpdate ).getMaxCount();
        const size_t end          = bChanged ? count : _cursor + MathUtil::min<size_t>( count - _cursor, limit );
        for ( ; _cursor < end; ++_cursor )
        {
            const GameObject* pObject = EditorSelectionSubsystem::resolveIn( pManager, listHandle[_cursor] );
            AABB              box{};
            const bool        bNoObjectBox = pObject == nullptr || pObject->isRenderHidden() || pObject->getWorldBox( box ) == false;
            if ( bNoObjectBox )
                continue;
            if ( _listPending.size() < EditorVisualizerDrawList::kMaxDrawnSelectionCount )
            {
                _listPending.push_back( listHandle[_cursor] );
                _listPendingBox.push_back( box );
                continue;
            }
            _pendingRestBox  = _bPendingHasRest ? _pendingRestBox.unionWith( box ) : box;
            _bPendingHasRest = true;
        }
        const bool bRoundDone = _cursor >= count;
        const bool bOneUpdate = bRoundDone && updateCursor == 0;
        if ( bRoundDone )
        {
            _listDrawn.swap( _listPending );
            _listDrawnBox.swap( _listPendingBox );
            _restBox  = _pendingRestBox;
            _bHasRest = _bPendingHasRest;
            restart();
        }
        // 플레이 중의 상자는 앞 갱신에서 모은 값이면 늦다. 이번 갱신 하나로 한 바퀴를 돌았으면 방금 읽은 값이다.
        if ( bScenePlaying && bOneUpdate == false )
            refreshDrawnBoxes( pManager );
    }

    void SelectionBoundsSweep::refreshDrawnBoxes( GameObjectManager* pManager )
    {
        for ( size_t index = 0; index < _listDrawn.size(); ++index )
        {
            const GameObject* pObject = EditorSelectionSubsystem::resolveIn( pManager, _listDrawn[index] );
            if ( pObject != nullptr )
                (void)pObject->getWorldBox( _listDrawnBox[index] ); // 상자를 잃으면 앞 값을 두고 다음 바퀴가 목록에서 뺀다
        }
    }

    void SelectionBoundsSweep::restart()
    {
        _listPending.clear();
        _listPendingBox.clear();
        _cursor          = 0;
        _bPendingHasRest = false;
    }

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
