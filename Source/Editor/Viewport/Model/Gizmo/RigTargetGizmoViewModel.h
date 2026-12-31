/**
 * @file RigTargetGizmoViewModel.h
 * @brief 리그 대상 오프셋 기즈모의 Model 쪽입니다 — 리그 디버그 창과 함께 보는 편집 상태(`RigTargetGizmoViewModel`), 기즈모가 그릴 값 모으기, 기즈모(View)가 보낸 명령(끌기 · 놓기) 적용.
 * @details 리그 디버그 창이 대상을 고르고(`RigTargetGizmoViewModel::_objectID` · `_targetIndex`), 리그 타깃 모드(View `Viewport/RigTargetGizmoVisualizer.cpp`)가 그 대상에 기즈모를 그린다. 창이 대상을 고르면 그 모드가 켜지고 놓으면 선택 모드로 돌아간다.
 *          끄는 동안의 값은 `_pending` 이고, 놓으면 리그 파일에 되써 넣는다(`RigSaveParams::writeToRigFile`, 파일 글 전후가 되돌리기 하나) — 파일 감시가 다시 읽어 인스턴스에
 *          들어올 때까지 기즈모는 `_pending` 에 남는다. 창(패널 층)과 시각화(뷰포트 층)가 다른 층이라 상태는 아래 층의 `EditorViewportToolSubsystem` 이 소유한다.
 *          명령과 그 순서는 트랜스폼 기즈모의 것(`EditorGizmoCommand` · `EditorGizmoDragTracker::stepSingle`)을 쓴다 — 언리얼 컴포넌트 비주얼라이저가 끌기를 트랜잭션으로 감싸는 자리. ImGui 를 모릅니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"

#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"

#include "Engine/Animation/Skeletal/Pose.h"

namespace sw
{
    class CameraComponent;
    class PoseModifierComponent;
} // namespace sw

namespace sw::editor
{
    class EditorViewportMouseCapture;

    /** @brief 대상 오프셋 기즈모의 편집 상태입니다. 파일 머리말 참고. */
    struct SW_EDITOR_API RigTargetGizmoViewModel
    {
        /** @brief 리그 타깃 모드의 id 입니다(모드 등록 줄 · 명령 · 키 범위가 함께 쓴다). */
        static constexpr const utf8* kModeID = "viewport.mode.rig_target";

        /** @brief 기즈모가 이번 프레임에 그릴 값입니다(`RigTargetGizmoViewModel::gather`). */
        struct State
        {
            float4x4         _view{};       ///< 활성 카메라의 뷰 행렬
            float4x4         _projection{}; ///< 캔버스 비율로 본 투영 행렬
            float4x4         _world{};      ///< 기즈모를 놓을 대상의 월드 행렬(남겨 둔 값이 있으면 그 값)
            GameObjectHandle _object{};     ///< 대상의 리그 컴포넌트를 가진 오브젝트(명령 순서가 끄는 대상을 가른다)
            bool             _bAvailable{ false };
            bool             _bRotate{ false };
        };

        BoneTransform          _pending{};
        string                 _status{};      ///< 지난 저장 결과 줄
        uint64                 _objectID{ 0 }; ///< 기즈모를 놓은 대상의 오브젝트(0 이면 없음)
        optional<uint32>       _targetIndex;   ///< 기즈모를 놓은 대상 번호(없으면 비어 있다)
        EditorGizmoDragTracker _drag;          ///< 기즈모 명령 순서(끌기 → 놓기)
        uint8                  _bPending{ SW_FALSE };
        uint8                  _bDragging{ SW_FALSE }; ///< 이번 끌기가 값을 옮겼다 — 놓을 때 파일에 쓴다

        /**
         * @brief 고른 대상의 기즈모 값을 @p outState 에 모읍니다(메인 씬). 놓은 값이 파일에서 다시 읽혔으면 남겨 둔 값을 버린다.
         * @details 대상이 있는 동안 뷰포트 마우스(@p mouseCapture)를 가져가 선택 기즈모 · 클릭 선택이 비킨다. 대상이 없으면 놓는다.
         *          @p pActiveCamera 가 없으면 대상이 없는 것과 같다.
         */
        void gather( const CameraComponent* pActiveCamera, float32 canvasAspect, State& outState, EditorViewportMouseCapture& mouseCapture );
        /**
         * @brief 기즈모 명령들을 차례로 적용합니다. 끌기는 옮긴 행렬을 대상의 부모 공간으로 옮겨 남겨 두고, 놓기는 남겨 둔 값을 리그 파일에 되써 넣는다(되돌리기 하나).
         * @details 잡기는 받지 않는다(되돌리기는 파일 글 전후다). 옮기지 않은 끌기의 놓기는 쓰지 않는다. 저장하지 못했으면 남겨 둔 값을 버려 기즈모가 파일 값으로 돌아온다.
         */
        void apply( const vector<EditorGizmoCommand>& listCommand );

        /** @brief 활성 씬 오브젝트 @p objectID 의 리그 컴포넌트입니다. 없으면 nullptr 입니다. 리그 디버그 창도 이것으로 찾는다. */
        static PoseModifierComponent* findModifier( uint64 objectID );
    };
} // namespace sw::editor
