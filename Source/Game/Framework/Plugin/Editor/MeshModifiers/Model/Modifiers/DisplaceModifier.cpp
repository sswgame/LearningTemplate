/**
 * @file DisplaceModifier.cpp
 * @brief 표면을 밀어내는 모디파이어(메뉴 Surface)입니다. 대상 표면에 붙이는 Conform 은 `ConformModifier.cpp` 입니다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /**
     * @brief 높이 맵 대신 절차 함수 sin(2π f u + 위상) · cos(2π f v + 위상) 값만큼 법선 방향으로 옮기는 모디파이어입니다.
     * @details u, v 는 주축에 수직인 두 성분이다. 양이 0 이면 항등이다. 텍스처 높이 맵 변위(Displace Render Target 등)는 `AssetPath` 매개변수와
     *          `IMeshModifierInputs::acquireTexture` 로 별도 모디파이어가 맡는다.
     */
    class DisplaceModifier final : public MeshModifier
    {
    public:
        DisplaceModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Displacement strength along the normal (0 = no change)", "m" ) )
        },
            _frequencyParam{ addParam( MeshModifierParamDef{ "Frequency", MeshModifierParamKind::Float, kFrequencyRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( nullptr, "Pattern repeats per unit length" ) ) },
            _phaseParam{ addParam( MeshModifierParamDef{ "Phase", MeshModifierParamKind::Float, kAngleRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( nullptr, "Offset of the pattern", "deg" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Moves vertices along their normals by a procedural sine pattern."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyDisplace( context.toAxisPoint( point._position ), context.toAxisPoint( point._normal ), getFloat( _amountParam ),
                                                                                       getFloat( _frequencyParam ), getFloat( _phaseParam ) ) );
        }

    private:
        uint32 _amountParam;
        uint32 _frequencyParam;
        uint32 _phaseParam;
    };

    SW_MESH_MODIFIER( DisplaceModifier, "displace", "Displace", "Surface", SW_MODIFIER_DISPLACE );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 앞선 변위 모디파이어가 낸 정점을 상자나 구 안으로 잘라 넣는 모디파이어입니다.
     * @details 모드 0 = 끔(항등), 1 = 상자(성분마다 [최소, 최대] 로 자름), 2 = 구(기즈모 중심에서 반경 밖이면 반경 위로 당김).
     *          범위는 모디파이어 공간 값이다. `fitToBounds` 는 최소 · 최대를 메시 상자로, 반경을 상자 대각선 절반으로 맞춘다.
     *          기본(`Clamp Displacement` 끔)은 "결과 위치"를 자른다. 켜면 스택 입력(변형 전 원본, 모디파이어 공간) 대비 "변위 벡터"를 자른다 —
     *          상자 모드는 변위 성분마다 [최소, 최대], 구 모드는 변위 길이를 반경 이하로. 원본 위치는 모디파이어 스택이 `needsOriginalPosition` 을 보고 채운다.
     *          GPU 미리보기에는 원본 위치가 없으므로 변위 자르기를 켜면 CPU 로만 돈다.
     */
    class DisplaceLimitsModifier final : public MeshModifier
    {
    public:
        DisplaceLimitsModifier()
            : MeshModifier()
            , _modeParam{
                  addParam( MeshModifierParamDef{ "Mode", MeshModifierParamKind::Int, { 0.0f, 2.0f }, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Range", "0 = off, 1 = clamp to box Min/Max, 2 = clamp to sphere Radius" ) )
        },
            _minParam{ addParam( MeshModifierParamDef{ "Min", MeshModifierParamKind::Vector3, kWorldPositionRange, float3{ -1.0f, -1.0f, -1.0f } }.withLayout( "Range", "Lower corner of the clamp box (Mode 1)", "m" ) ) },
            _maxParam{ addParam( MeshModifierParamDef{ "Max", MeshModifierParamKind::Vector3, kWorldPositionRange, float3{ 1.0f, 1.0f, 1.0f } }.withLayout( "Range", "Upper corner of the clamp box (Mode 1)", "m" ) ) },
            _radiusParam{ addParam( MeshModifierParamDef{ "Radius", MeshModifierParamKind::Float, kFarDistanceRange, float3{ 1.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Radius ).withLayout( "Range", "Clamp sphere radius around the origin (Mode 2)", "m" ) ) },
            _clampDisplacementParam{ addParam( MeshModifierParamDef{ "Clamp Displacement", MeshModifierParamKind::Bool, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Range", "Clamp the offset from the original (stack input) position instead of the resulting position" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Clamps vertices, or their displacement, into a box or a sphere."; }

        bool supportsGPU() const override { return getBool( _clampDisplacementParam ) == false; }

        bool needsOriginalPosition() const override { return getBool( _clampDisplacementParam ); }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& /*context*/ ) const override
        {
            // 변위 자르기면 원본을 기준점으로 삼아 변위 벡터를 자르고, 아니면 원점 기준으로 위치 자체를 자른다
            const bool   bDisplacement = getBool( _clampDisplacementParam ) && point._bHasOriginalPosition;
            const float3 origin        = bDisplacement ? point._originalPosition : float3{ 0.0f, 0.0f, 0.0f };
            const float3 offset        = point._position - origin;
            return origin + MeshModifier::fromFreePoint( shadermath::MeshModifierMath::applyDisplaceLimits( MeshModifier::toFreePoint( offset ), MeshModifier::toFreePoint( getVector3( _minParam ) ),
                                                                                                            MeshModifier::toFreePoint( getVector3( _maxParam ) ), offset.getLength(),
                                                                                                            getFloat( _radiusParam ), getInt( _modeParam ) ) );
        }

    protected:
        void onFitToBounds( const AABB& modifierBounds ) override
        {
            if ( modifierBounds.isValid() == false )
                return;
            setVector3( _minParam, modifierBounds._min );
            setVector3( _maxParam, modifierBounds._max );
            setScalar( _radiusParam, modifierBounds.getSize().getLength() * 0.5f );
        }

    private:
        uint32 _modeParam;
        uint32 _minParam;
        uint32 _maxParam;
        uint32 _radiusParam;
        uint32 _clampDisplacementParam;
    };

    SW_MESH_MODIFIER( DisplaceLimitsModifier, "displacelimits", "Displace Limits", "Surface", SW_MODIFIER_DISPLACELIMITS );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 기즈모 중심 둘레를 주축 방향으로 볼록(양수)하거나 오목(음수)하게 찌르는 모디파이어입니다.
     * @details 무게 = (1 - (d / 반지름)²)^감쇠 (d < 반지름), d 는 중심까지의 거리. 양이 0 이면 항등이다. 상자에 맞추면 반지름이 상자 반폭이 된다.
     */
    class PokeModifier final : public MeshModifier
    {
    public:
        PokeModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Height of the bump at the center (0 = no change, negative dents)", "m" ) )
        },
            _radiusParam{ addParam( MeshModifierParamDef{ "Radius", MeshModifierParamKind::Float, kPokeRadiusRange, float3{ 1.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Radius ).withLayout( nullptr, "Radius of the affected area", "m" ) ) },
            _falloffParam{ addParam( MeshModifierParamDef{ "Falloff", MeshModifierParamKind::Float, kExponentRange, float3{ 2.0f, 0.0f, 0.0f } }.withLayout( nullptr, "Sharpness of the bump edge (higher = narrower peak)" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Pokes a smooth bump or dent along the main axis around the gizmo center."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyPoke( context.toAxisPoint( point._position ), point._position.getLength(), getFloat( _amountParam ),
                                                                                   getFloat( _radiusParam ), getFloat( _falloffParam ) ) );
        }

    protected:
        void onFitToBounds( const AABB& modifierBounds ) override
        {
            const float3 size = modifierBounds.getSize();
            setScalar( _radiusParam, 0.5f * MathUtil::max( size._x, MathUtil::max( size._y, size._z ) ) );
        }

    private:
        static constexpr MeshModifierParamRange kPokeRadiusRange{ 0.001f, 10000.0f }; ///< 0 이 될 수 없는 영향 반경(m)

    private:
        uint32 _amountParam;
        uint32 _radiusParam;
        uint32 _falloffParam;
    };

    SW_MESH_MODIFIER( PokeModifier, "poke", "Poke", "Surface", SW_MODIFIER_POKE );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 법선 방향으로 밀어내는(Inflate) 모디파이어입니다. 음수는 안으로 줄입니다. 양이 0 이면 항등입니다.
     */
    class PushModifier final : public MeshModifier
    {
    public:
        PushModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Distance along the normal (0 = no change, negative shrinks)", "m" ) )
        }
        {
        }

        const utf8* getDescription() const override { return "Pushes vertices along their normals to inflate or shrink the mesh."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& /*context*/ ) const override
        {
            return MeshModifier::fromFreePoint( shadermath::MeshModifierMath::addScaled( MeshModifier::toFreePoint( point._position ), MeshModifier::toFreePoint( point._normal ), getFloat( _amountParam ) ) );
        }

    private:
        uint32 _amountParam;
    };

    SW_MESH_MODIFIER( PushModifier, "push", "Push", "Surface", SW_MODIFIER_PUSH );
} // namespace sw::editor
