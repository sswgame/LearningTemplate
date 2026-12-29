/**
 * @file RigTargetGizmoVisualizer.cpp
 * @brief 리그 대상 오프셋 기즈모 시각화(MVVM View)입니다 — 값(`RigTargetGizmoViewModel::gather`)으로 기즈모를 그리고 ImGuizmo 조작을 명령으로 냅니다.
 * @details 모으기 · 적용과 리그 파일 되쓰기(되돌리기 하나)는 Model `RigTargetGizmoViewModel`, 명령 순서는 트랜스폼 기즈모와 같은 `EditorGizmoDragTracker`. 편집 상태는 리그 디버그 창과 함께 보는 `RigTargetGizmoViewModel` 다.
 */
#include "pch.h"

#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorViewportProjection.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/Gizmo/RigTargetGizmoViewModel.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>
#include <ImGuizmo.h>

namespace sw::editor
{
    namespace
    {
        struct RigTargetGizmoVisualizerInternal
        {
            /** @brief ImGuizmo 가 주고받는 행렬 배열의 칸 수(4 x 4)입니다. */
            static constexpr uint32 kGizmoMatrixFloatCount = 16;
            /** @brief 시각화 목록에서의 차례입니다(리그 디버그 창에 있을 때와 같다). */
            static constexpr int32 kVisualizerOrder = 900;

            /**
             * @brief 창이 고른 자기 유닛 대상에 뷰포트 기즈모를 그리고, 끌기 · 놓기를 명령으로 내 Model 에 적용합니다(RigEditing R2).
             * @details 조작은 워크스페이스의 이동 · 회전을 따른다(크기는 이동). 마우스 양보는 모으기가 한다.
             */
            static void process( const EditorViewportVisualizerArgs& args )
            {
                const float32                  aspect = args._canvasSize._x / ( args._canvasSize._y > 0.0f ? args._canvasSize._y : 1.0f );
                RigTargetGizmoViewModel::State state;
                RigTargetGizmoViewModel&       edit = args._pTools->getRigTargetGizmo();
                edit.gather( args._pActiveCamera, aspect, state, args._pTools->getMouseCapture() );
                if ( state._bAvailable == false )
                    return;

                float32 arrView[kGizmoMatrixFloatCount];
                float32 arrProj[kGizmoMatrixFloatCount];
                float32 arrMatrix[kGizmoMatrixFloatCount];
                EditorViewportProjection::storeGizmoMatrix( arrView, state._view );
                EditorViewportProjection::storeGizmoMatrix( arrProj, state._projection );
                EditorViewportProjection::storeGizmoMatrix( arrMatrix, state._world );
                ImGuizmo::SetDrawlist( args._pDrawList );
                ImGuizmo::SetRect( args._canvasPosition._x, args._canvasPosition._y, args._canvasSize._x, args._canvasSize._y );
                ImGuizmo::Enable( true );
                const ImGuizmo::OPERATION operation = state._bRotate ? ImGuizmo::ROTATE : ImGuizmo::TRANSLATE;
                float4x4                  movedWorld{};
                const bool                bMoved = ImGuizmo::Manipulate( arrView, arrProj, operation, ImGuizmo::LOCAL, arrMatrix, nullptr, nullptr );
                if ( bMoved )
                    EditorViewportProjection::loadGizmoMatrix( movedWorld, arrMatrix );
                // 잡기 스냅샷이 없다(되돌리기는 놓을 때 쓴 파일 글 전후) — 누름은 넘기지 않는다.
                vector<EditorGizmoCommand> listCommand;
                edit._drag.stepSingle( EditorGizmoTarget{ state._object, state._world }, false, ImGuizmo::IsUsing(), bMoved ? &movedWorld : nullptr, false, listCommand );
                if ( listCommand.empty() == false )
                    edit.apply( listCommand );
            }
        };
    } // namespace

    SW_EDITOR_VISUALIZER_TOOL( RigTargetGizmo, "rig_target_gizmo", RigTargetGizmoVisualizerInternal::kVisualizerOrder, ::sw::editor::EditorIconName{}, SW_LOCKEYREF( "EdVisualizer", "RigTargetGizmoLabel" ),
                               SW_LOCKEYREF( "EdVisualizer", "RigTargetGizmoTip" ), true,
                               &RigTargetGizmoVisualizerInternal::process, nullptr );
} // namespace sw::editor
