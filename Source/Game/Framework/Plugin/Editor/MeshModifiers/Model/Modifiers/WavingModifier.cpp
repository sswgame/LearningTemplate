/**
 * @file WavingModifier.cpp
 * @brief 한쪽 끝이 고정된 깃발처럼 펄럭이는 모디파이어입니다.
 * @details d = 고정 축 좌표 - (상자 시작 + 고정 위치), d ≤ 0 인 점은 고정(그대로). 비율 k = d / 고정 축 길이.
 *          변위(주축, 고정 축과 같으면 그다음 축) = 진폭 · k · sin(2π (d / 파장 - 속도 · 시간)).
 *          진폭이 0 이면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 깃발 펄럭임입니다. */
    class WavingModifier final : public MeshModifier
    {
    public:
        WavingModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Shape", "Wave height; 0 leaves the mesh unchanged", "m" ) )
        },
            _wavelengthParam{ addParam( MeshModifierParamDef{ "Wavelength", MeshModifierParamKind::Float, kWavelengthRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Shape", "Distance between wave crests", "m" ) ) },
            _speedParam{ addParam( MeshModifierParamDef{ "Speed", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Animation", "How fast waves travel; 0 freezes them" ) ) },
            _fixedAxisParam{ addParam( MeshModifierParamDef{ "Fixed Axis", MeshModifierParamKind::Axis, { 0.0f, 2.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Range", "Axis along which the fixed edge is measured" ) ) },
            _fixedPositionParam{ addParam( MeshModifierParamDef{ "Fixed Position", MeshModifierParamKind::Float, kDistanceRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Range", "Distance from the bounds start that stays still", "m" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Waves the mesh like a flag fixed along one edge."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32  fixedAxis  = getAxisIndex( _fixedAxisParam );
            const uint32  moveAxis   = shadermath::MeshModifierMath::selectOtherAxis( context._axisIndex, fixedAxis );
            const float32 coordinate = shadermath::MeshModifierMath::computeWavingCoordinate(
                MeshModifier::getComponent( point._position, moveAxis ), MeshModifier::getComponent( point._position, fixedAxis ), getFloat( _amplitudeParam ), getFloat( _wavelengthParam ),
                getFloat( _speedParam ), getFloat( _fixedPositionParam ), MeshModifier::getComponent( context._bounds._min, fixedAxis ),
                MeshModifier::getComponent( context._bounds.getSize(), fixedAxis ), context.getTime(), context._bounds.isValid() );
            float3 result = point._position;
            MeshModifier::setComponent( result, moveAxis, coordinate );
            return result;
        }

    private:
        uint32 _amplitudeParam;
        uint32 _wavelengthParam;
        uint32 _speedParam;
        uint32 _fixedAxisParam;
        uint32 _fixedPositionParam;
    };

    SW_MESH_MODIFIER( WavingModifier, "waving", "Waving", "Wave" );
} // namespace sw::editor
