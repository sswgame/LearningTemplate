/**
 * @file PageFlipModifier.cpp
 * @brief 종이를 넘기듯 한쪽 끝부터 원통에 감아 뒤집는 모디파이어입니다.
 * @details 종이 면의 법선 = 주축(기즈모 축), 넘기는 방향 = `Flip Axis`(주축과 같으면 다음 축). u = 넘기는 축 좌표, h = 주축 좌표.
 *          말림선 c = u 최대 - 진행도 · 폭(상자 기준). u ≤ c 인 점은 그대로, 넘어선 점은 호 길이 s = u - c 만큼 반지름 r 원통에 감긴다:
 *          s ≤ π r 이면 θ = s / r, u' = c + (r - h) sin θ, h' = r - (r - h) cos θ; 넘으면 뒤집혀 평평히 눕는다: u' = c - (s - π r), h' = 2r - h.
 *          진행도 0 이면 말림선이 끝이라 항등, 1 이면 종이 전체가 시작선(u 최소)을 넘어 뒤집힌다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 종이 넘김입니다. */
    class PageFlipModifier final : public MeshModifier
    {
    public:
        PageFlipModifier()
            : MeshModifier()
            , _progressParam{
                  addParam( MeshModifierParamDef{ "Progress", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "How far the page is turned; 0 is flat, 1 is fully turned" ) )
        },
            _radiusParam{ addParam( MeshModifierParamDef{ "Curl Radius", MeshModifierParamKind::Float, kWavelengthRange, float3{ 0.25f, 0.0f, 0.0f } }.withLayout( nullptr, "Radius of the curl roll", "m" ) ) },
            _flipAxisParam{ addParam( MeshModifierParamDef{ "Flip Axis", MeshModifierParamKind::Axis, { 0.0f, 2.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( nullptr, "Axis the page turns across" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Curls the mesh like a page being turned."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32                        liftAxis = context._axisIndex;
            const uint32                        flipAxis = shadermath::MeshModifierMath::selectOtherAxis( getAxisIndex( _flipAxisParam ), liftAxis );
            const shadermath::ModifierPagePoint page     = shadermath::MeshModifierMath::applyPageFlip(
                MeshModifier::getComponent( point._position, flipAxis ), MeshModifier::getComponent( point._position, liftAxis ), getFloat( _progressParam ), getFloat( _radiusParam ),
                MeshModifier::getComponent( context._bounds._min, flipAxis ), MeshModifier::getComponent( context._bounds._max, flipAxis ), context._bounds.isValid() );
            float3 result = point._position;
            MeshModifier::setComponent( result, flipAxis, page._coordinate );
            MeshModifier::setComponent( result, liftAxis, page._height );
            return result;
        }

    private:
        uint32 _progressParam;
        uint32 _radiusParam;
        uint32 _flipAxisParam;
    };

    SW_MESH_MODIFIER( PageFlipModifier, "pageflip", "Page Flip", "Deform" );
} // namespace sw::editor
