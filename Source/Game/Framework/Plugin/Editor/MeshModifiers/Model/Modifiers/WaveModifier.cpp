/**
 * @file WaveModifier.cpp
 * @brief 물결 · 흔들림 모디파이어(메뉴 Wave)입니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /**
     * @brief 다음 축(주축 + 1)을 따라 흐르는 사인 물결로 주축 방향을 밀어내는 모디파이어입니다.
     * @details 변위 = 진폭 · sin(2π · u / 파장 + 위상 + 속도 · 시간) · exp(-감쇠 · |u|). 진폭이 0 이면 항등이다. 속도가 있으면 시간에 따라 흐른다(Waving 의 자리).
     */
    class WaveModifier final : public MeshModifier
    {
    public:
        WaveModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Wave", "Wave height", "m" ) )
        },
            _wavelengthParam{ addParam( MeshModifierParamDef{ "Wavelength", MeshModifierParamKind::Float, kWavelengthRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Wave", "Distance between crests", "m" ) ) },
            _phaseParam{ addParam( MeshModifierParamDef{ "Phase", MeshModifierParamKind::Float, kAngleRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Wave", "Wave offset", "deg" ) ) },
            _decayParam{ addParam( MeshModifierParamDef{ "Decay", MeshModifierParamKind::Float, kAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Falloff", "How fast the wave fades with distance" ) ) },
            _speedParam{ addParam( MeshModifierParamDef{ "Speed", MeshModifierParamKind::Float, kMultiTurnRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Animation", "Phase change per second of preview time", "deg/s" ) ) }
        {
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyWave( context.toAxisPoint( point._position ), getFloat( _amplitudeParam ), getFloat( _wavelengthParam ),
                                                                                   getFloat( _phaseParam ), getFloat( _decayParam ), getFloat( _speedParam ), context.getTime(), false ) );
        }

    private:
        uint32 _amplitudeParam;
        uint32 _wavelengthParam;
        uint32 _phaseParam;
        uint32 _decayParam;
        uint32 _speedParam;
    };

    SW_MESH_MODIFIER( WaveModifier, "wave", "Wave", "Wave", SW_MODIFIER_WAVE );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 한쪽 끝이 고정된 깃발처럼 펄럭이는 모디파이어입니다.
     * @details d = 고정 축 좌표 - (상자 시작 + 고정 위치), d ≤ 0 인 점은 고정(그대로). 비율 k = d / 고정 축 길이.
     *          변위(주축, 고정 축과 같으면 그다음 축) = 진폭 · k · sin(2π (d / 파장 - 속도 · 시간)).
     *          진폭이 0 이면 항등이다.
     */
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

    SW_MESH_MODIFIER( WavingModifier, "waving", "Waving", "Wave", SW_MODIFIER_WAVING );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 기즈모 중심에서 퍼지는 동심원 물결로 주축 방향을 밀어내는 모디파이어입니다.
     * @details 변위 = 진폭 · sin(2π · r / 파장 + 위상 + 속도 · 시간) · exp(-감쇠 · r), r 은 주축에 수직인 평면에서 중심까지의 거리. 진폭이 0 이면 항등이다.
     */
    class RippleModifier final : public MeshModifier
    {
    public:
        RippleModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Ripple", "Ripple height", "m" ) )
        },
            _wavelengthParam{ addParam( MeshModifierParamDef{ "Wavelength", MeshModifierParamKind::Float, kWavelengthRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Ripple", "Distance between rings", "m" ) ) },
            _phaseParam{ addParam( MeshModifierParamDef{ "Phase", MeshModifierParamKind::Float, kAngleRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Ripple", "Ring offset", "deg" ) ) },
            _decayParam{ addParam( MeshModifierParamDef{ "Decay", MeshModifierParamKind::Float, kAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Falloff", "How fast the rings fade away from the center" ) ) },
            _speedParam{ addParam( MeshModifierParamDef{ "Speed", MeshModifierParamKind::Float, kMultiTurnRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Animation", "Phase change per second of preview time", "deg/s" ) ) }
        {
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyWave( context.toAxisPoint( point._position ), getFloat( _amplitudeParam ), getFloat( _wavelengthParam ),
                                                                                   getFloat( _phaseParam ), getFloat( _decayParam ), getFloat( _speedParam ), context.getTime(), true ) );
        }

    private:
        uint32 _amplitudeParam;
        uint32 _wavelengthParam;
        uint32 _phaseParam;
        uint32 _decayParam;
        uint32 _speedParam;
    };

    SW_MESH_MODIFIER( RippleModifier, "ripple", "Ripple", "Wave", SW_MODIFIER_RIPPLE );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 기즈모 중심에서 바깥으로 퍼져 나가며 시간에 따라 감쇠하는 물결 모디파이어입니다.
     * @details r = 주축에 수직인 평면에서 중심까지의 거리, 파면 = 속도 · 시간.
     *          변위(주축) = 진폭 · sin(2π (r - 파면) / 파장) · exp(-감쇠 · 시간) · 반경 감쇠, 파면이 아직 닿지 않은 점(r > 파면)은 0.
     *          반경 감쇠는 반경이 0 이면 1, 아니면 saturate(1 - r / 반경). 진폭이 0 이면 항등이고, 시간 0 에서는 파면이 원점이라 변위가 없다.
     */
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
            _speedParam{ addParam( MeshModifierParamDef{ "Speed", MeshModifierParamKind::Float, kRingSpeedRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Animation", "How fast rings travel outward; 0 freezes them", "m/s" ) ) },
            _dampingParam{ addParam( MeshModifierParamDef{ "Damping", MeshModifierParamKind::Float, kAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Range", "How fast rings fade with distance; 0 means no fading" ) ) },
            _radiusParam{ addParam( MeshModifierParamDef{ "Radius", MeshModifierParamKind::Float, kFarDistanceRange, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Radius ).withLayout( "Range", "Maximum reach of the ripple; 0 means unlimited", "m" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Sends an animated ring ripple outward from the center over time."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyDynamicRipple( context.toAxisPoint( point._position ), getFloat( _amplitudeParam ), getFloat( _wavelengthParam ),
                                                                                            getFloat( _speedParam ), getFloat( _dampingParam ), getFloat( _radiusParam ), context.getTime() ) );
        }

    private:
        static constexpr MeshModifierParamRange kRingSpeedRange{ 0.0f, 1000.0f }; ///< 물결이 바깥으로 가는 속도(m/s)

    private:
        uint32 _amplitudeParam;
        uint32 _wavelengthParam;
        uint32 _speedParam;
        uint32 _dampingParam;
        uint32 _radiusParam;
    };

    SW_MESH_MODIFIER( DynamicRippleModifier, "dynamicripple", "Dynamic Ripple", "Wave", SW_MODIFIER_DYNAMICRIPPLE );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 바람에 흔들리는 나무처럼 높이의 제곱에 비례해 옆으로 휘는 모디파이어입니다.
     * @details 높이 h = 주축 좌표 - (상자 아래 + 뿌리 높이), h ≤ 0 인 점(뿌리)은 그대로. t = h / 주축 길이.
     *          옆 변위 = 풍향(주축 성분을 뺀 단위 벡터) · 세기 · (1 + 흔들림 · sin(2π · 주파수 · 시간)) · t².
     *          풍향이 주축과 평행하거나 세기가 0 이면 항등이다.
     */
    class TreeBendModifier final : public MeshModifier
    {
    public:
        TreeBendModifier()
            : MeshModifier()
            , _strengthParam{
                  addParam( MeshModifierParamDef{ "Strength", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Shape", "Bend amount; 0 leaves the mesh unchanged" ) )
        },
            _windParam{ addParam( MeshModifierParamDef{ "Wind Direction", MeshModifierParamKind::Vector3, { -1.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Shape", "Direction the mesh bends toward" ) ) },
            _swayParam{ addParam( MeshModifierParamDef{ "Sway", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.5f, 0.0f, 0.0f } }.withLayout( "Animation", "Portion of the bend that oscillates over time; 0 is static" ) ) },
            _frequencyParam{ addParam( MeshModifierParamDef{ "Frequency", MeshModifierParamKind::Float, kAmountRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Animation", "Sway oscillations per second; 0 stops swaying", "Hz" ) ) },
            _rootHeightParam{ addParam( MeshModifierParamDef{ "Root Height", MeshModifierParamKind::Float, kDistanceRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Shape", "Height above the bounds bottom below which nothing bends", "m" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Bends a tree-like mesh in the wind, more toward the top."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            float3 wind = getVector3( _windParam );
            MeshModifier::setComponent( wind, context._axisIndex, 0.0f );
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyTreeBend( context.toAxisPoint( point._position ), context.toAxisPoint( wind ), wind.getLength(), getFloat( _strengthParam ),
                                                                                       getFloat( _swayParam ), getFloat( _frequencyParam ), getFloat( _rootHeightParam ), context.getAxisLowerBound(),
                                                                                       context.getAxisLength(), context.getTime(), context._bounds.isValid() ) );
        }

    private:
        uint32 _strengthParam;
        uint32 _windParam;
        uint32 _swayParam;
        uint32 _frequencyParam;
        uint32 _rootHeightParam;
    };

    SW_MESH_MODIFIER( TreeBendModifier, "treebend", "Tree Bend", "Wave", SW_MODIFIER_TREEBEND );
} // namespace sw::editor
