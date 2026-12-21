/**
 * @file DisplaceLimitsModifier.cpp
 * @brief 앞선 변위 모디파이어가 낸 정점을 상자나 구 안으로 잘라 넣는 모디파이어입니다.
 * @details 모드 0 = 끔(항등), 1 = 상자(성분마다 [최소, 최대] 로 자름), 2 = 구(기즈모 중심에서 반경 밖이면 반경 위로 당김).
 *          범위는 모디파이어 공간 값이다. `fitToBounds` 는 최소 · 최대를 메시 상자로, 반경을 상자 대각선 절반으로 맞춘다.
 *          기본(`Clamp Displacement` 끔)은 "결과 위치"를 자른다. 켜면 스택 입력(변형 전 원본, 모디파이어 공간) 대비 "변위 벡터"를 자른다 —
 *          상자 모드는 변위 성분마다 [최소, 최대], 구 모드는 변위 길이를 반경 이하로. 원본 위치는 모디파이어 스택이 `needsOriginalPosition` 을 보고 채운다.
 *          GPU 미리보기에는 원본 위치가 없으므로 변위 자르기를 켜면 CPU 로만 돈다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 변위 범위 제한입니다. */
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

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            (void)context;
            // 변위 자르기면 원본을 기준점으로 삼아 변위 벡터를 자르고, 아니면 원점 기준으로 위치 자체를 자른다
            const bool   bDisplacement = getBool( _clampDisplacementParam ) && point._bHasOriginalPosition;
            const float3 origin        = bDisplacement ? point._originalPosition : float3{ 0.0f, 0.0f, 0.0f };
            const float3 offset        = point._position - origin;
            return origin + MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applyDisplaceLimits( MeshModifier::toAxisPoint( offset, 0 ), MeshModifier::toAxisPoint( getVector3( _minParam ), 0 ),
                                                                                                            MeshModifier::toAxisPoint( getVector3( _maxParam ), 0 ), offset.getLength(),
                                                                                                            getFloat( _radiusParam ), getInt( _modeParam ) ),
                                                         0 );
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
