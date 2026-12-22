#include "pch.h"

#include "Editor/Viewport/EditorViewportGizmo.h"

#include "Core/Base/Constants.h"

#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/Model/EditorViewportOverlayBars.h"
#include "Editor/Viewport/Model/EditorViewportProjection.h"

#include <imgui.h>
#include <ImGuizmo.h>

namespace sw::editor
{
    namespace
    {
        struct EditorViewportGizmoInternal
        {
            /// 가운데 마크의 반폭(글자 크기 비율) — ImGuizmo 의 가운데 사각형(화면 평면 이동)보다 작게, 누른 자리가 축 손잡이에 닿지 않는다
            static constexpr float32 kCenterMarkHalfFontRatio = 0.25f;

            /** @brief 이번 프레임의 기즈모 조작(이동 · 회전 · 크기), 좌표계, 스냅 값입니다. 모은 값 · 툴바 설정에서 한 번 만듭니다. */
            struct GizmoSetup
            {
                ImGuizmo::OPERATION _operation{ ImGuizmo::TRANSLATE };
                ImGuizmo::MODE      _mode{ ImGuizmo::WORLD };
                float32             _arrSnap[3]{ 0.0f, 0.0f, 0.0f };

                bool hasSnap() const { return _arrSnap[0] > 0.0f; }
            };

            /** @brief 조작과 좌표계, 툴바의 스냅 설정으로 설정을 만듭니다. */
            static GizmoSetup makeSetup( const GizmoOperation operation, const bool bLocalSpace, const EditorViewportOverlayBars& overlayBars )
            {
                GizmoSetup setup;
                setup._mode       = bLocalSpace ? ImGuizmo::LOCAL : ImGuizmo::WORLD;
                float32 snapValue = 0.0f;
                if ( operation == GizmoOperation::Rotate )
                {
                    setup._operation = ImGuizmo::ROTATE;
                    snapValue        = overlayBars._bRotationSnap ? overlayBars._rotationSnapValue : 0.0f;
                }
                else if ( operation == GizmoOperation::Scale )
                {
                    setup._operation = ImGuizmo::SCALE;
                    snapValue        = overlayBars._bScaleSnap ? overlayBars._scaleSnapValue : 0.0f;
                }
                else
                {
                    snapValue = overlayBars._bGridSnap ? overlayBars._gridSnapValue : 0.0f;
                }
                setup._arrSnap[0] = setup._arrSnap[1] = setup._arrSnap[2] = snapValue;
                return setup;
            }

            /** @brief 대상들의 무게중심입니다. */
            static float3 computeCentroid( const vector<EditorGizmoTarget>& listTarget )
            {
                float3 center{};
                for ( const EditorGizmoTarget& target : listTarget )
                {
                    center = center + target._world.getTranslation();
                }
                const float32 invCount = 1.0f / static_cast<float32>( listTarget.size() );
                return float3{ center._x * invCount, center._y * invCount, center._z * invCount };
            }

            static bool wasGizmoPressed() { return ImGuizmo::IsOver() && EditorInputGUI::getPointerState().wasPressed( EditorMouseButton::Left ); }
        };
    } // namespace

    EditorViewportGizmo::EditorViewportGizmo()
        : _listCommand{}
        , _listDragTarget{}
        , _arrGroupMatrix{}
        , _lastDrawFrame{ constant::invalid_index::kInt32 }
        , _lastObjectCount{ 0 }
        , _tracker{}
        , _bHovered{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool EditorViewportGizmo::isMouseOverDrawnGizmo() const
    {
        const bool bDrawnLastFrame = EditorWidgets::isCurrentOrPreviousFrame( _lastDrawFrame );
        return isDragging() || ( bDrawnLastFrame && ( ImGuizmo::IsOver() || ImGuizmo::IsUsing() ) );
    }

    void EditorViewportGizmo::draw( const EditorGizmoViewState& state, const float32* pView, const float32* pProj, const float2& canvasPosition, const float2& canvasSize,
                                    const EditorViewportOverlayBars& overlayBars, const utf8* pCenterMark )
    {
        _listCommand.clear();
        _bHovered = SW_FALSE;
        if ( state._bEditsAllowed == false || state._listTarget.empty() )
        {
            endDrag();
            return;
        }

        _lastDrawFrame   = ImGui::GetFrameCount();
        _lastObjectCount = static_cast<uint32>( state._listTarget.size() );
        if ( pCenterMark != nullptr && EditorAutomationMarks::isEnabled() )
            recordCenterMark( pCenterMark, state._listTarget, pView, pProj, canvasPosition, canvasSize );
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect( canvasPosition._x, canvasPosition._y, canvasSize._x, canvasSize._y );
        // beginFrame 이 프레임마다 끈다. 캔버스가 이번 프레임에 그려졌고 편집이 허용될 때(위에서 걸렀다)만 켠다. 꺼 둔 상태이면 그리기만 하고 조작을 받지 않는다.
        ImGuizmo::Enable( true );

        const EditorViewportGizmoInternal::GizmoSetup setup = EditorViewportGizmoInternal::makeSetup( state._operation, state._bLocalSpace, overlayBars );
        const float32*                                pSnap = setup.hasSnap() ? setup._arrSnap : nullptr;
        const uint32                                  op    = static_cast<uint32>( setup._operation );
        const uint32                                  mode  = static_cast<uint32>( setup._mode );
        if ( state._listTarget.size() > 1 )
        {
            manipulateGroup( state, pView, pProj, op, mode, pSnap );
            return;
        }
        // 표면 붙이기는 이동에서만, 미리 보기 범위가 아닐 때만 한다.
        const bool bSurfaceSnap = setup._operation == ImGuizmo::TRANSLATE && overlayBars._bSurfaceSnap && state._bPreviewScope == false;
        manipulateSingle( state._listTarget[0], pView, pProj, op, mode, pSnap, bSurfaceSnap );
    }

    void EditorViewportGizmo::manipulateSingle( const EditorGizmoTarget& target, const float32* pView, const float32* pProj, uint32 operation, uint32 gizmoMode,
                                                const float32* pSnap, bool bSurfaceSnap )
    {
        float32 arrMatrix[16];
        EditorViewportProjection::storeGizmoMatrix( arrMatrix, target._world );
        const bool bPressed = EditorViewportGizmoInternal::wasGizmoPressed();
        float4x4   movedWorld{};
        const bool bMoved = ImGuizmo::Manipulate( pView, pProj, static_cast<ImGuizmo::OPERATION>( operation ), static_cast<ImGuizmo::MODE>( gizmoMode ), arrMatrix, nullptr, pSnap );
        if ( bMoved )
            EditorViewportProjection::loadGizmoMatrix( movedWorld, arrMatrix );
        _bHovered = ImGuizmo::IsOver() ? SW_TRUE : SW_FALSE;
        _listDragTarget.clear();
        _tracker.stepSingle( target, bPressed, ImGuizmo::IsUsing(), bMoved ? &movedWorld : nullptr, bSurfaceSnap, _listCommand );
    }

    void EditorViewportGizmo::manipulateGroup( const EditorGizmoViewState& state, const float32* pView, const float32* pProj, uint32 operation, uint32 gizmoMode,
                                               const float32* pSnap )
    {
        if ( _tracker.isTracking() == false )
        {
            float4x4 groupWorld{};
            groupWorld.setTranslation( EditorViewportGizmoInternal::computeCentroid( state._listTarget ) );
            EditorViewportProjection::storeGizmoMatrix( _arrGroupMatrix, groupWorld );
            if ( EditorViewportGizmoInternal::wasGizmoPressed() )
            {
                // 누른 순간의 그룹 기준 상대 행렬 — 끄는 동안 대상의 월드 행렬은 이것 × 그룹 행렬이다.
                _listDragTarget.clear();
                const float4x4 invGroup = groupWorld.inverse();
                for ( const EditorGizmoTarget& target : state._listTarget )
                {
                    _listDragTarget.push_back( EditorGizmoTarget{ target._object, target._world * invGroup } );
                }
                _tracker.captureGroup( state._listTarget, _listCommand );
            }
        }

        vector<EditorGizmoTarget> listWorld;
        if ( ImGuizmo::Manipulate( pView, pProj, static_cast<ImGuizmo::OPERATION>( operation ), static_cast<ImGuizmo::MODE>( gizmoMode ), _arrGroupMatrix, nullptr, pSnap ) )
        {
            float4x4 groupWorld{};
            EditorViewportProjection::loadGizmoMatrix( groupWorld, _arrGroupMatrix );
            listWorld.reserve( _listDragTarget.size() );
            for ( const EditorGizmoTarget& relative : _listDragTarget )
            {
                listWorld.push_back( EditorGizmoTarget{ relative._object, relative._world * groupWorld } );
            }
        }
        _bHovered = ImGuizmo::IsOver() ? SW_TRUE : SW_FALSE;
        _tracker.stepGroup( ImGuizmo::IsUsing(), std::move( listWorld ), _listCommand );
    }

    void EditorViewportGizmo::endDrag()
    {
        _tracker.end( _listCommand );
        _listDragTarget.clear();
    }

    void EditorViewportGizmo::recordCenterMark( const utf8* pMark, const vector<EditorGizmoTarget>& listTarget, const float32* pView, const float32* pProj, const float2& canvasPosition,
                                                const float2& canvasSize )
    {
        const float3 center = EditorViewportGizmoInternal::computeCentroid( listTarget );
        float4x4     viewProjection{};
        EditorViewportProjection::loadViewProjection( pView, pProj, viewProjection );
        ImVec2 screen{};
        if ( EditorViewportProjectionUtil::projectPoint( viewProjection, center, canvasPosition, canvasSize, screen ) == false )
            return;
        const float32 half = ImGui::GetFontSize() * EditorViewportGizmoInternal::kCenterMarkHalfFontRatio;
        EditorAutomationMarks::recordRect( pMark, float2{ screen.x - half, screen.y - half }, float2{ screen.x + half, screen.y + half } );
    }
} // namespace sw::editor
