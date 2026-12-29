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

#include "Engine/Rendering/Visual/CameraWindowView.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/ObjectFwd.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class PlanarReflectionComponent
     * @brief 캡처 카메라 오브젝트에 붙습니다. 게임 카메라의 눈을 거울 평면에 비친 자리에 자기 카메라를 놓습니다.
     * @details 언리얼 `PlanarReflection` · 유니티 HDRP `Planar Reflection Probe` 의 자리입니다. 거울에 비친 눈이 거울을 창으로 보는 카메라입니다(`CameraWindowView`).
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

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 게임 카메라를 옮기는 컴포넌트가 앞 그룹에서 돈 뒤에 본다

        explicit PlanarReflectionComponent( GameObject& owner );
        ~PlanarReflectionComponent() override = default;

        /** @brief 게임 카메라의 눈에 맞춰 캡처 카메라를 놓습니다. */
        void onTick( TickContext& context ) override;

        /** @brief 거울 오브젝트를 정합니다. */
        void setMirrorObject( GameObjectHandle mirror ) { _mirrorObject = mirror; }

    private:
        friend struct PlanarReflectionComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /**
         * @brief 거울 월드 행렬과 보는 눈으로 반사 카메라를 구합니다(순수 함수 — 테스트가 직접 부릅니다).
         * @param mirrorWorld 내장 도형 "Sprite" 거울의 월드 행렬(X · Y 축 길이가 거울의 너비 · 높이)
         * @param viewerEye   보는 눈(같은 좌표계)
         * @return 눈이 거울 평면에 붙었거나 거울 크기가 0 이면 값이 없다
         */
        static optional<CameraWindowView> computeView( const float4x4& mirrorWorld, const float3& viewerEye );

    private:
        PROPERTY( Category = "Reflection", DisplayName = "Mirror Object", Tooltip = "Object that draws the built-in Sprite quad used as the mirror surface" )
        GameObjectHandle _mirrorObject{};
    };
} // namespace sw
