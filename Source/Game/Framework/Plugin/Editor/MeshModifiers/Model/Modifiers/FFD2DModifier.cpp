/**
 * @file FFD2DModifier.cpp
 * @brief 스프라이트 사각형 메시(XY 평면)에 2 차원 격자 자유 형태 변형(베른슈타인 FFD)을 거는 모디파이어입니다. Z 는 그대로 둡니다.
 * @details 스프라이트 메시(`SlicedSpriteDef`)는 XY 평면에 폭 · 높이로 놓인 사각형이라, 3 차원 격자(`LatticeModifier`) 대신 XY 만 보는 단순판을 따로 둔다.
 *          격자 상자 = 입력 정점 상자의 XY. 정규 좌표 (s, t) ∈ [0,1]^2 에서 변형 = (s, t) + Σ_i Σ_j B(i; s) · B(j; t) · D_ij,
 *          D_ij 는 제어점 (i, j) 의 이동량(상자 크기 비율)이다. 베른슈타인 기저는 선형 정밀도가 있어 이동량이 모두 0 이면 정확히 항등이다.
 *          이동량은 `Offsets` 목록에 제어점 순서(i + 해상도X · j)로 dx dy 두 개씩 둔다. 모자란 항목은 0, 넘치는 항목은 버린다 —
 *          해상도를 바꾸면 같은 목록을 새 격자 순서로 다시 읽는다. 상자 폭이나 높이가 0 이면 그 축은 그대로 둔다.
 *          해상도 범위와 베른슈타인 기저는 3 차원 격자의 것을 그대로 쓴다(`LatticeModifier::kMinResolution` · `kMaxResolution` · `computeBernstein`).
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifiers/LatticeModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/ModifierGizmoLogic.h"

#include "mesh_modifier_math.hlsli" // 격자 상자 좌표 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief XY 평면 2D 격자 FFD 입니다. */
    class FFD2DModifier final : public MeshModifier
    {
    public:
        /** @brief Offsets 표의 열 — 제어점 하나의 dx · dy(stride 2, 상자 크기 비율). */
        static constexpr MeshModifierListColumn kArrColumn[] = {
            {"dX", MeshModifierListColumnKind::Float},
            {"dY", MeshModifierListColumnKind::Float},
        };

        /** @brief 제어점 하나가 Offsets 에서 차지하는 원소 수입니다. */
        static constexpr uint32 kOffsetStride = MeshModifierListColumn::computeStride( kArrColumn );

        FFD2DModifier()
            : MeshModifier()
            , _resolutionXParam{
                  addParam( makeResolutionParam( "Resolution X", "Control point count along X" ) )
        }
            , _resolutionYParam{ addParam( makeResolutionParam( "Resolution Y", "Control point count along Y" ) ) }
            , _offsetsParam{ addParam( MeshModifierParamDef{ "Offsets", MeshModifierParamKind::NumberList, { -2.0f, 2.0f }, float3{ 0.0f, 0.0f, 0.0f }, kOffsetStride, "dx dy per control point (i + resX * j), box-size ratio" }.withColumns( kArrColumn ).withLayout( "Control Points", "Control point offsets as a ratio of the box size" ) ) }
        {
        }

        const utf8* getDescription() const override { return "2D free-form lattice deform on the XY plane for sprite meshes; Z is left unchanged."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const vector<float32>& listOffset = getNumberList( _offsetsParam );
            if ( listOffset.empty() )
                return point._position;
            const float3 size  = context._bounds.getSize();
            const bool   bUseX = context._bounds.isValid() && size._x > MathUtil::kEpsilon;
            const bool   bUseY = context._bounds.isValid() && size._y > MathUtil::kEpsilon;
            if ( bUseX == false && bUseY == false )
                return point._position;
            const int32   countX = getCountX();
            const int32   countY = getCountY();
            const float32 coordS = shadermath::MeshModifierMath::computeLatticeFraction( point._position._x, context._bounds._min._x, size._x, bUseX );
            const float32 coordT = shadermath::MeshModifierMath::computeLatticeFraction( point._position._y, context._bounds._min._y, size._y, bUseY );

            float32 arrWeightX[LatticeModifier::kMaxResolution];
            float32 arrWeightY[LatticeModifier::kMaxResolution];
            LatticeModifier::computeBernstein( countX - 1, coordS, arrWeightX );
            LatticeModifier::computeBernstein( countY - 1, coordT, arrWeightY );

            const size_t pointCount = listOffset.size() / kOffsetStride;
            float32      deltaS     = 0.0f;
            float32      deltaT     = 0.0f;
            for ( int32 indexY = 0; indexY < countY; ++indexY )
            {
                for ( int32 indexX = 0; indexX < countX; ++indexX )
                {
                    const size_t controlIndex = static_cast<size_t>( indexX ) + MathUtil::multiplySize( countX, indexY );
                    if ( controlIndex >= pointCount )
                        continue;
                    const float32 weight = arrWeightX[indexX] * arrWeightY[indexY];
                    deltaS += listOffset[controlIndex * kOffsetStride] * weight;
                    deltaT += listOffset[controlIndex * kOffsetStride + 1] * weight;
                }
            }
            return float3{ shadermath::MeshModifierMath::computeFFDCoordinate( point._position._x, deltaS, size._x, bUseX ),
                           shadermath::MeshModifierMath::computeFFDCoordinate( point._position._y, deltaT, size._y, bUseY ), point._position._z };
        }

        /** @brief 입력 정점 상자의 XY 격자에 이동량을 더한 제어점입니다(Z 는 상자 가운데). */
        void collectControlGrid( const AABB& inputBox, MeshModifierControlGrid& outGrid ) const override
        {
            outGrid = MeshModifierControlGrid{};
            if ( inputBox.isValid() == false )
                return;
            outGrid._box                      = inputBox;
            outGrid._countX                   = getCountX();
            outGrid._countY                   = getCountY();
            outGrid._bPlanar                  = true;
            const float3           size       = inputBox.getSize();
            const float32          middleZ    = inputBox.getCenter()._z;
            const vector<float32>& listOffset = getNumberList( _offsetsParam );
            for ( int32 indexY = 0; indexY < outGrid._countY; ++indexY )
            {
                for ( int32 indexX = 0; indexX < outGrid._countX; ++indexX )
                {
                    const size_t  controlIndex = static_cast<size_t>( indexX ) + MathUtil::multiplySize( outGrid._countX, indexY );
                    const bool    bHasOffset   = controlIndex * kOffsetStride + 1 < listOffset.size();
                    const float32 offsetX      = bHasOffset ? listOffset[controlIndex * kOffsetStride] : 0.0f;
                    const float32 offsetY      = bHasOffset ? listOffset[controlIndex * kOffsetStride + 1] : 0.0f;
                    const float32 coordS       = static_cast<float32>( indexX ) / static_cast<float32>( outGrid._countX - 1 ) + offsetX;
                    const float32 coordT       = static_cast<float32>( indexY ) / static_cast<float32>( outGrid._countY - 1 ) + offsetY;
                    outGrid._listLocal.push_back( float3{ inputBox._min._x + coordS * size._x, inputBox._min._y + coordT * size._y, middleZ } );
                }
            }
        }

        /** @brief 제어점의 이동량(dx · dy)에 더합니다. 대칭이면 짝 점은 그 축 성분을 뒤집어 더한다. */
        void dragControlPoint( int32 index, const float3& delta, bool bMirror, uint32 mirrorAxis ) override
        {
            const int32  countX     = getCountX();
            const int32  countY     = getCountY();
            const size_t pointCount = MathUtil::multiplySize( countX, countY );
            if ( index < 0 || static_cast<size_t>( index ) >= pointCount )
                return;
            vector<float32> listOffset = getNumberList( _offsetsParam );
            if ( listOffset.size() < pointCount * kOffsetStride )
                listOffset.resize( pointCount * kOffsetStride, 0.0f );
            const size_t point = static_cast<size_t>( index );
            listOffset[point * kOffsetStride] += delta._x;
            listOffset[point * kOffsetStride + 1] += delta._y;
            if ( bMirror )
            {
                const optional<int32> mirror = ModifierGizmoLogic::findMirrorIndex( index, countX, countY, 1, mirrorAxis );
                if ( mirror.has_value() && *mirror != index )
                {
                    const size_t mirrorPoint = static_cast<size_t>( *mirror );
                    listOffset[mirrorPoint * kOffsetStride] += mirrorAxis == 0 ? -delta._x : delta._x;
                    listOffset[mirrorPoint * kOffsetStride + 1] += mirrorAxis == 1 ? -delta._y : delta._y;
                }
            }
            setNumberList( _offsetsParam, listOffset );
            onParamsChanged();
        }

    private:
        /** @brief 해상도 매개변수 선언입니다. 범위와 처음 값은 3 차원 격자와 같다. */
        static MeshModifierParamDef makeResolutionParam( const utf8* pName, const utf8* pTooltip )
        {
            return MeshModifierParamDef{
                pName, MeshModifierParamKind::Int, LatticeModifier::kResolutionRange, float3{ static_cast<float32>( LatticeModifier::kDefaultResolution ), 0.0f, 0.0f }
            }
                .withLayout( "Lattice", pTooltip );
        }

        int32 getCountX() const { return LatticeModifier::clampResolution( getInt( _resolutionXParam ) ); }
        int32 getCountY() const { return LatticeModifier::clampResolution( getInt( _resolutionYParam ) ); }

    private:
        uint32 _resolutionXParam;
        uint32 _resolutionYParam;
        uint32 _offsetsParam;
    };

    SW_MESH_MODIFIER( FFD2DModifier, "ffd2d", "FFD 2D (Sprite)", "Lattice", SW_MODIFIER_FFD2D );
} // namespace sw::editor
