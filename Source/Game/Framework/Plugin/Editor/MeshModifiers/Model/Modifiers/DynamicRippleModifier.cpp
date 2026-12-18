/**
 * @file DynamicRippleModifier.cpp
 * @brief 기즈모 중심에서 바깥으로 퍼져 나가며 시간에 따라 감쇠하는 물결 모디파이어입니다.
 * @details r = 주축에 수직인 평면에서 중심까지의 거리, 파면 = 속도 · 시간.
 *          변위(주축) = 진폭 · sin(2π (r - 파면) / 파장) · exp(-감쇠 · 시간) · 반경 감쇠, 파면이 아직 닿지 않은 점(r > 파면)은 0.
 *          반경 감쇠는 반경이 0 이면 1, 아니면 saturate(1 - r / 반경). 진폭이 0 이면 항등이고, 시간 0 에서는 파면이 원점이라 변위가 없다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 퍼져 나가는 감쇠 물결입니다. */
    class DynamicRippleModifier final : public MeshModifier
    {
    public:
        DynamicRippleModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Shape", "Ripple height; 0 leaves the mesh unchanged", "m" ) )
        },
            _wavelengthParam{ addParam( MeshModifierParamDef{ "Wavelength", MeshModifierParamKind::Float, kWavelengthRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Shape", "Distance between rings", "m" ) ) },
            _speedParam{ addParam( MeshModifierParamDef{ "Speed", MeshModifierParamKind::Float, { 0.0f, 1000.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Animation", "How fast rings travel outward; 0 freezes them", "m/s" ) ) },
            _dampingParam{ addParam( MeshModifierParamDef{ "Damping", MeshModifierParamKind::Float, kAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Range", "How fast rings fade with distance; 0 means no fading" ) ) },
            _radiusParam{ addParam( MeshModifierParamDef{ "Radius", MeshModifierParamKind::Float, kFarDistanceRange, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Radius ).withLayout( "Range", "Maximum reach of the ripple; 0 means unlimited", "m" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Sends an animated ring ripple outward from the center over time."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32 axis = context._axisIndex;
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applyDynamicRipple( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _amplitudeParam ),
                                                                                                  getFloat( _wavelengthParam ), getFloat( _speedParam ), getFloat( _dampingParam ),
                                                                                                  getFloat( _radiusParam ), context.getTime() ),
                                                axis );
        }

    private:
        uint32 _amplitudeParam;
        uint32 _wavelengthParam;
        uint32 _speedParam;
        uint32 _dampingParam;
        uint32 _radiusParam;
    };

    SW_MESH_MODIFIER( DynamicRippleModifier, "dynamicripple", "Dynamic Ripple", "Wave" );
} // namespace sw::editor
