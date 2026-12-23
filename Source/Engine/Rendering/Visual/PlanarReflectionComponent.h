/**
 * @file PlanarReflectionComponent.h
 * @brief 평면 거울의 반사 화면을 그리는 캡처 카메라를 거울과 보는 눈에 맞춰 놓습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/ObjectFwd.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 거울에 비친 눈이 거울 사각형을 화면 가득 보는 카메라 자세 · 렌즈입니다. */
    struct PlanarReflectionView
    {
        float3     _eye{};                 ///< 눈을 거울 평면에 비친 자리
        quaternion _rotation{};            ///< 거울 면에 수직으로, 보는 쪽을 향한다
        float2     _lensShift{};           ///< 거울이 비스듬히 보일 때 투영 중심을 옮기는 값(`CameraComponent::setLensShift`)
        float32    _fovY{ 0.0f };          ///< 수직 시야각(라디안)
        float32    _aspect{ 1.0f };        ///< 거울의 가로 / 세로
        float32    _planeDistance{ 0.0f }; ///< 눈에서 거울 평면까지의 거리 — 근평면이 여기라 거울 뒤의 것은 잘린다
    };

    /**
     * @class PlanarReflectionComponent
     * @brief 캡처 카메라 오브젝트에 붙습니다. 게임 카메라의 눈을 거울 평면에 비친 자리에 자기 카메라를 놓습니다.
     * @details 언리얼 `PlanarReflection` · 유니티 HDRP `Planar Reflection Probe` 의 자리입니다. 비스듬한 근평면 행렬 대신 카메라를 거울 면에 수직으로
     *          세우고 렌즈 시프트로 거울 사각형을 맞춥니다 — 근평면이 곧 거울 평면이라 투영 행렬을 따로 만들지 않고 거울 뒤의 것이 잘립니다.
     *
     *          거울은 내장 도형 "Sprite"(XY 평면 ±0.5)를 그리는 오브젝트이고 크기는 그 월드 배율입니다. 카메라의 출력은 렌더 텍스처이며 가로세로 비가
     *          거울과 같아야 합니다(다르면 오류를 남기고 움직이지 않습니다). 거울 머티리얼은 그 텍스처를 좌우를 뒤집어 읽습니다(planar_mirror.hlsl).
     *          거울 메시는 `_renderFlags` 의 `_bRenderInCapture` 를 끕니다 — 반사 텍스처를 그리는 동안 그 텍스처를 읽는 드로우가 없어야 합니다.
     *
     *          shortcut: 게임 카메라 하나의 시점만 맞춘다(분할 화면의 둘째 눈은 첫째 눈의 그림을 본다). 거울 속 거울은 지난 프레임 그림이다.
     */
    REFLECT( Category = "Rendering", DisplayName = "Planar Reflection", Tooltip = "Places this capture camera so that its picture is the reflection seen in a flat mirror" )
    class SW_API PlanarReflectionComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup         = TickGroup::PostUpdate; ///< 게임 카메라를 옮기는 컴포넌트가 앞 그룹에서 돈 뒤에 본다
        static constexpr float32   kMinEyeDistance    = 0.01f;                 ///< 눈이 거울에 이보다 가깝거나 뒤에 있으면 그리지 않는다(m)
        static constexpr float32   kMaxAspectMismatch = 0.02f;                 ///< 거울과 렌더 텍스처의 가로세로 비가 이만큼까지 달라도 된다(비율)

        explicit PlanarReflectionComponent( GameObject& owner );
        ~PlanarReflectionComponent() override = default;

        /** @brief 게임 카메라의 눈에 맞춰 캡처 카메라를 놓습니다. */
        void onTick( TickContext& context ) override;

        /**
         * @brief 거울 월드 행렬과 보는 눈으로 반사 카메라를 구합니다(순수 함수 — 테스트가 직접 부릅니다).
         * @param mirrorWorld 내장 도형 "Sprite" 거울의 월드 행렬(X · Y 축 길이가 거울의 너비 · 높이)
         * @param viewerEye   보는 눈(같은 좌표계)
         * @return 눈이 거울 평면에 붙었거나 거울 크기가 0 이면 값이 없다
         */
        static optional<PlanarReflectionView> computeView( const float4x4& mirrorWorld, const float3& viewerEye );

        /** @brief 거울 오브젝트를 정합니다. */
        void setMirrorObject( GameObjectHandle mirror ) { _mirrorObject = mirror; }

    private:
        PROPERTY( Category = "Reflection", DisplayName = "Mirror Object", Tooltip = "Object that draws the built-in Sprite quad used as the mirror surface" )
        GameObjectHandle _mirrorObject{};
    };
} // namespace sw
