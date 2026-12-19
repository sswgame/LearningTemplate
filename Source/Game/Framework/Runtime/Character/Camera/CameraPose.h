/**
 * @file CameraPose.h
 * @brief 카메라 한 장면의 값입니다. 위치, 회전, 렌즈, 카메라별 후처리 값(엔진의 `PostProcessValues`)을 담습니다.
 * @details 렌즈는 시야각, 직교 높이, 투영, 근평면과 원평면, 초점, 조리개, 시프트입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/Graphics/View/CameraDepthOfFieldValues.h"
#include "Engine/Graphics/View/PostProcessValues.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CameraComponent;
    struct CameraDampingDef;
    struct CameraShakeOffset;
    struct Ray;

} // namespace sw

namespace sw
{
    /**
     * @struct CameraPose
     * @brief 카메라가 놓일 월드 위치, 회전, 렌즈입니다. 프리셋 계산, 블렌드, 감쇠가 이 값 하나를 주고받으며 컴포넌트는 모릅니다.
     * @details 회전은 앞이 +Z, 위가 +Y 인 엔진 규칙(`quaternion::makeFromYawPitchRoll`)입니다. 각은 라디안, 거리는 m 입니다.
     *          후처리 값(`_postProcess`)은 프리셋의 `<PostProcess>` 섹션이고, 포즈를 카메라에 쓰면 카메라 컴포넌트로 가서 렌더러가 뷰마다 읽습니다.
     *          피사계 심도 렌즈 값(`_depthOfField`, 엔진)도 같은 길로 카메라 컴포넌트와 렌더 뷰까지 가서 피사계 심도 패스가 읽는다.
     *          렌즈 시프트(`_lensShift`)도 카메라 컴포넌트에 써서 투영 행렬이 비대칭이 된다(`CameraComponent::getLensShift`).
     *          가림 구멍(`_occlusionHole`)도 포즈에 싣는다. 디렉터 카메라를 뷰 타깃으로 따라가는 카메라 매니저는 포즈만 옮겨 그리므로, 카메라에만 두면
     *          화면을 그리는 카메라에 구멍이 닿지 않는다(언리얼 PlayerCameraManager 도 뷰 타깃의 POV 와 후처리를 함께 받는다).
     *          상태(디렉터의 블렌드 스택)는 `StateIO::reflected` 로 `RuntimeState` 칸 전부를 싣는다 — 손으로 칸을 고르면 새 후처리 칸이 빠진다.
     */
    REFLECT()
    struct SW_GAME_API CameraPose
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        quaternion _rotation{};
        PROPERTY( RuntimeState )
        float3 _position{};
        PROPERTY( RuntimeState )
        PostProcessValues _postProcess{};
        PROPERTY( RuntimeState )
        CameraDepthOfFieldValues _depthOfField{}; ///< 초점 거리(m), 조리개 f 값(0 = 없음), 센서 높이(mm)
        PROPERTY( Transient )
        float4 _occlusionHole{}; ///< 가림 구멍(`CameraComponent::getOcclusionHole` 과 같은 꼴, 반지름 0 이면 없음). 디렉터가 프레임마다 다시 정해 상태 저장에 싣지 않는다
        PROPERTY( RuntimeState )
        float2 _lensShift{}; ///< 투영 중심을 화면 크기 비율만큼 옮긴다(건축 사진의 시프트 렌즈). +x 오른쪽, +y 위
        PROPERTY( RuntimeState )
        float32 _fieldOfViewY{ 0.70f }; ///< 수직 시야각(rad) — 원근일 때
        PROPERTY( RuntimeState )
        float32 _orthoHeight{ 10.0f }; ///< 화면 높이(m) — 직교일 때
        PROPERTY( RuntimeState )
        float32 _nearPlane{ 0.1f };
        PROPERTY( RuntimeState )
        float32 _farPlane{ 100.0f };
        PROPERTY( RuntimeState )
        uint8 _bOrthographic{ SW_FALSE };

        /**
         * @brief 포즈를 카메라에 씁니다. 렌즈와 월드 위치, 회전을 쓰고 스케일은 지금 것을 지킵니다.
         * @details 포즈는 월드 값이라 부모 아래에 둔 카메라도 같은 위치를 봅니다(`setWorldTransform`).
         */
        static void applyToCamera( CameraComponent& camera, const CameraPose& pose );
        /**
         * @brief 포즈를 카메라의 부모 공간에 씁니다. 렌즈와 로컬 위치, 회전을 씁니다. 대상이 카메라 주인의 로컬 값(1인칭의 눈 위치)일 때 씁니다.
         * @details 부모(몸 · 탈것)가 움직이고 돌면 카메라도 계층을 따라간다. 월드로 쓰면 부모를 버리고 원점 근처에 남는다.
         */
        static void applyToCameraLocal( CameraComponent& camera, const CameraPose& pose );
        /** @brief 렌즈(원근 · 직교, 시야각, 높이, 가까운 · 먼 면, 피사계 심도), 후처리 값, 가림 구멍만 씁니다(자리 · 회전은 두지 않는다). */
        static void applyLensToCamera( CameraComponent& camera, const CameraPose& pose );
        /** @brief 카메라의 지금 월드 위치, 회전, 렌즈를 포즈로 읽습니다. 뷰 타깃 블렌드의 입력입니다. */
        static CameraPose makePoseFromCamera( const CameraComponent& camera );
        /**
         * @brief 카메라가 그리는 화면의 가로/세로 비율입니다.
         * @details 렌더 텍스처 출력이면 그 텍스처 크기, 화면 출력이면 게임이 그려지는 뷰포트(`CameraRegistry::getViewportWidth/Height` — 에디터 게임 뷰의
         *          이미지 또는 게임 창의 백버퍼, 엔진이 틱 전에 적는다)에 화면 사각형을 곱한 크기로 센다. 창 크기를 쓰지 않는다 — 에디터 게임 뷰는 창의 일부다.
         *          뷰포트를 모르면(씬 밖 카메라, 엔진 루프 없는 테스트 · 서버) `CameraTarget::kDefaultAspectRatio` 이다.
         */
        static float32 computeAspectRatio( const CameraComponent& camera );

        /**
         * @brief 두 포즈를 @p weight(0 = @p from, 1 = @p to)로 섞습니다. 몸통은 `CameraPoseBlender.cpp` 다.
         * @details 위치, 시야각, 직교 높이, 근평면과 원평면은 선형 보간이고, 회전은 짧은 쪽 구면 보간입니다. 직교와 원근은 섞지 않고 가중치 0.5 에서 바꿉니다.
         *          Cinemachine 도 투영을 섞지 않습니다. 두 투영 사이의 행렬은 어느 쪽 화면과도 닮지 않기 때문입니다.
         */
        [[nodiscard]] static CameraPose blend( const CameraPose& from, const CameraPose& to, float32 weight );
        /**
         * @brief @p current 를 @p target 쪽으로 @p deltaTime 만큼 지수 감쇠합니다.
         * @details 곡선은 1 - e^(-dt/시간 상수)이라서 프레임 수와 상관없이 같다. 위치와 회전만 감쇠하고 렌즈는 @p target 의 것을 쓴다. 몸통은 `CameraPresetCatalog.cpp` 다.
         */
        [[nodiscard]] static CameraPose damp( const CameraPose& current, const CameraPose& target, const CameraDampingDef& damping, float32 deltaTime );
        /** @brief 포즈에 흔들림을 더합니다. 위치는 포즈의 축으로 더하고, 회전은 포즈 회전 뒤에(카메라 로컬) 곱합니다. 몸통은 `CameraShakeOffset.cpp` 다. */
        [[nodiscard]] static CameraPose applyShake( const CameraPose& pose, const CameraShakeOffset& offset );
        /**
         * @brief 포즈의 화면 점을 지나는 광선입니다. 화면 점 @p mouseNormalized 는 왼쪽 위가 (0, 0), 오른쪽 아래가 (1, 1) 입니다.
         * @details 직교 포즈는 광선이 모두 카메라 앞 방향과 나란하고 시작점이 화면 평면 위에서 옮겨진다. 원근 포즈는 카메라 위치에서 시야각만큼 벌어진다.
         *          마우스 고르기(땅 점 찾기)에 쓴다. 디렉터가 지금 낸 포즈를 넘기면 블렌드 중에도 화면에 보이는 그대로 고른다. 몸통은 `CameraModeState.cpp` 다.
         * @param aspectRatio 화면의 가로/세로이다(`computeAspectRatio`).
         */
        [[nodiscard]] static Ray computeScreenRay( const CameraPose& pose, float32 aspectRatio, const float2& mouseNormalized );
        /**
         * @brief `computeScreenRay` 의 역입니다. 월드 점 @p point 의 화면 점(왼쪽 위 (0, 0), 오른쪽 아래 (1, 1))을 구합니다. 원근 포즈에서 카메라 뒤의 점이면 false 입니다.
         * @details 렌즈 시프트 · 흔들림은 보지 않는다. 카메라 가림 구멍(`<Occlusion mode="Hole">`)이 대상의 화면 자리를 잡는 데 쓴다.
         */
        [[nodiscard]] static bool computeScreenPoint( const CameraPose& pose, float32 aspectRatio, const float3& point, float2& outNormalized );
    };
} // namespace sw
