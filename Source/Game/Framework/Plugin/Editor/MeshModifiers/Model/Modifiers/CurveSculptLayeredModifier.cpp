/**
 * @file CurveSculptLayeredModifier.cpp
 * @brief 곡선 조각 층 여러 개(목록)를 겹쳐 법선 방향으로 미는 모디파이어입니다.
 * @details 층 하나 = (u, v, 반경, 높이). u, v, 반경은 상자 수직 평면 비율 [0,1] 좌표이고, 층 중심에서의 거리 d / 반경 이 1 보다 작으면
 *          높이 × 모양 곡선(d / 반경) 을 더한다. 모양 곡선은 층 번호와 같은 번호의 "Layer Curves" 항목이 있으면(키가 하나 이상) 그것을,
 *          없으면 모든 층이 함께 쓰는 "Shape" 곡선을 쓴다. 목록이 비면 항등이다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

namespace sw::editor
{
    /** @brief 겹친 곡선 조각입니다. */
    class CurveSculptLayeredModifier final : public MeshModifier
    {
    public:
        /** @brief Layers 표의 열 — u · v · 반경 · 높이(stride 4). */
        static constexpr float32 kMaxLayerCount = 64.0f; ///< "Layers" 행과 "Layer Curves" 항목 수 상한

        static constexpr MeshModifierListColumn kArrColumn[] = {
            {     "U", MeshModifierListColumnKind::Float},
            {     "V", MeshModifierListColumnKind::Float},
            {"Radius", MeshModifierListColumnKind::Float},
            {"Height", MeshModifierListColumnKind::Float},
        };

        CurveSculptLayeredModifier()
            : MeshModifier()
            , _shapeParam{
                  addParam( MeshModifierParamDef{ "Shape", MeshModifierParamKind::Curve, kSignedFactorRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withLayout( "Sculpt", "Falloff profile shared by every layer" ) )
        },
            _layersParam{ addParam( MeshModifierParamDef{ "Layers", MeshModifierParamKind::NumberList, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f }, 4, "u v radius height" }.withLayout( "Layers", "One row per layer: center (U, V), radius and height, in bounds fractions" ).withColumns( kArrColumn ) ) },
            _layerCurveParam{ addParam( MeshModifierParamDef{ "Layer Curves", MeshModifierParamKind::CurveList, { 0.0f, kMaxLayerCount }, float3{ 0.0f, 0.0f, 0.0f }, 1, "one falloff curve per layer" }.withLayout( "Layers", "Optional falloff curve for layer N (same order as the rows); layers without one use the Shape curve" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Stacks several curve-shaped bumps pushed along the normals."; }

        bool supportsGPU() const override { return true; }

        /**
         * @brief 층마다 낙하 곡선 표본을 싣는다(층 하나 = float4 8 개). 자기 곡선이 없는 층은 공용 Shape 곡선을 싣는다 - 셰이더가 층을 한 모양으로 읽는다.
         * @details 층 표(Layers)는 기본 매개변수 배치가 고정 매개변수 뒤에 싣는다(항목 수 · 원소 · 평탄한 값). 이 곡선들은 그 뒤에 항목 수만큼 이어 붙는다.
         */
        bool packGPUInputs( const MeshModifierContext& context, vector<float4>& outListValue ) const override
        {
            (void)context;
            const size_t              layerCount = getNumberList( _layersParam ).size() / 4;
            const vector<FloatCurve>& listCurve  = getParamValue( _layerCurveParam )._listCurve;
            for ( size_t layer = 0; layer < layerCount; ++layer )
            {
                const bool bOwnCurve = layer < listCurve.size() && listCurve[layer]._listKey.empty() == false;
                for ( uint32 sample = 0; sample < kGPUCurveSampleCount; sample += 4 )
                {
                    float32 arrValue[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                    for ( uint32 lane = 0; lane < 4; ++lane )
                    {
                        const float32 x = static_cast<float32>( sample + lane ) / static_cast<float32>( kGPUCurveSampleCount - 1 );
                        arrValue[lane]  = bOwnCurve ? *listCurve[layer].evaluate( x ) : evaluateCurve( _shapeParam, x ); // bOwnCurve 가 키를 확인했다
                    }
                    outListValue.push_back( float4{ arrValue[0], arrValue[1], arrValue[2], arrValue[3] } );
                }
            }
            return true;
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const vector<float32>&    listLayer = getNumberList( _layersParam );
            const vector<FloatCurve>& listCurve = getParamValue( _layerCurveParam )._listCurve;
            if ( listLayer.size() < 4 )
                return point._position;
            const uint32  axis   = context._axisIndex;
            const uint32  axisU  = ( axis + 1 ) % 3;
            const uint32  axisV  = ( axis + 2 ) % 3;
            const float3  size   = context._bounds.getSize();
            const float32 sizeU  = MathUtil::max( MeshModifier::getComponent( size, axisU ), MathUtil::kEpsilon );
            const float32 sizeV  = MathUtil::max( MeshModifier::getComponent( size, axisV ), MathUtil::kEpsilon );
            const float32 ratioU = ( MeshModifier::getComponent( point._position, axisU ) - MeshModifier::getComponent( context._bounds._min, axisU ) ) / sizeU;
            const float32 ratioV = ( MeshModifier::getComponent( point._position, axisV ) - MeshModifier::getComponent( context._bounds._min, axisV ) ) / sizeV;

            float32 height = 0.0f;
            for ( size_t index = 0; index + 3 < listLayer.size(); index += 4 )
            {
                const float32 radius = listLayer[index + 2];
                if ( radius <= MathUtil::kEpsilon )
                    continue;
                const float32 deltaU   = ratioU - listLayer[index];
                const float32 deltaV   = ratioV - listLayer[index + 1];
                const float32 distance = MathUtil::sqrt( deltaU * deltaU + deltaV * deltaV ) / radius;
                if ( distance >= 1.0f )
                    continue;
                const size_t layer     = index / 4;
                const bool   bOwnCurve = layer < listCurve.size() && listCurve[layer]._listKey.empty() == false;
                height += listLayer[index + 3] * ( bOwnCurve ? *listCurve[layer].evaluate( distance ) : evaluateCurve( _shapeParam, distance ) ); // bOwnCurve 가 키를 확인했다
            }
            return point._position + point._normal * height;
        }

    private:
        uint32 _shapeParam;
        uint32 _layersParam;
        uint32 _layerCurveParam;
    };

    SW_MESH_MODIFIER( CurveSculptLayeredModifier, "curvesculptlayered", "Curve Sculpt Layered", "Curve" );
} // namespace sw::editor
