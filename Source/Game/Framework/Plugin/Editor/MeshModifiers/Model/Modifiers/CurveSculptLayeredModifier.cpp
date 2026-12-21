/**
 * @file CurveSculptLayeredModifier.cpp
 * @brief 곡선 조각 층 여러 개(목록)를 겹쳐 법선 방향으로 미는 모디파이어입니다.
 * @details 층 하나 = (u, v, 반경, 높이). u, v, 반경은 상자 수직 평면 비율 [0,1] 좌표이고, 층 중심에서의 거리 d / 반경 이 1 보다 작으면
 *          높이 × 모양 곡선(d / 반경) 을 더한다. 모양 곡선은 층 번호와 같은 번호의 "Layer Curves" 항목이 있으면(키가 하나 이상) 그것을,
 *          없으면 모든 층이 함께 쓰는 "Shape" 곡선을 쓴다. 목록이 비면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 겹친 곡선 조각입니다. */
    class CurveSculptLayeredModifier final : public MeshModifier
    {
    public:
        static constexpr float32 kMaxLayerCount = 64.0f; ///< "Layers" 행과 "Layer Curves" 항목 수 상한

        /** @brief Layers 표의 열 — u · v · 반경 · 높이(원소 4 개). */
        static constexpr MeshModifierListColumn kArrColumn[] = {
            {     "U", MeshModifierListColumnKind::Float},
            {     "V", MeshModifierListColumnKind::Float},
            {"Radius", MeshModifierListColumnKind::Float},
            {"Height", MeshModifierListColumnKind::Float},
        };
        static constexpr size_t kLayerStride = MeshModifierListColumn::computeStride( kArrColumn );

        CurveSculptLayeredModifier()
            : MeshModifier()
            , _shapeParam{
                  addParam( MeshModifierParamDef{ "Shape", MeshModifierParamKind::Curve, kSignedFactorRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withLayout( "Sculpt", "Falloff profile shared by every layer" ) )
        },
            _layersParam{ addParam( MeshModifierParamDef{ "Layers", MeshModifierParamKind::NumberList, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f }, static_cast<uint32>( kLayerStride ), "u v radius height" }.withLayout( "Layers", "One row per layer: center (U, V), radius and height, in bounds fractions" ).withColumns( kArrColumn ) ) },
            _layerCurveParam{ addParam( MeshModifierParamDef{ "Layer Curves", MeshModifierParamKind::CurveList, { 0.0f, kMaxLayerCount }, float3{ 0.0f, 0.0f, 0.0f }, 1, "one falloff curve per layer" }.withLayout( "Layers", "Optional falloff curve for layer N (same order as the rows); layers without one use the Shape curve" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Stacks several curve-shaped bumps pushed along the normals."; }

        /**
         * @brief 층마다 낙하 곡선 표본을 싣는다(층 하나 = float4 8 개). 자기 곡선이 없는 층은 공용 Shape 곡선을 싣는다 - 셰이더가 층을 한 모양으로 읽는다.
         * @details 층 표(Layers)는 기본 매개변수 배치가 고정 매개변수 뒤에 싣는다(항목 수 · 원소 · 평탄한 값). 이 곡선들은 그 뒤에 항목 수만큼 이어 붙는다.
         */
        bool packGPUInputs( const MeshModifierContext& context, vector<float4>& outListValue ) const override
        {
            (void)context;
            const size_t              layerCount = getNumberList( _layersParam ).size() / kLayerStride;
            const vector<FloatCurve>& listCurve  = getParamValue( _layerCurveParam )._listCurve;
            for ( size_t layer = 0; layer < layerCount; ++layer )
            {
                float32 arrSample[kGPUCurveSampleCount];
                for ( uint32 sample = 0; sample < kGPUCurveSampleCount; ++sample )
                {
                    arrSample[sample] = evaluateLayerCurve( listCurve, layer, static_cast<float32>( sample ) / static_cast<float32>( kGPUCurveSampleCount - 1 ) );
                }
                packFloats( arrSample, kGPUCurveSampleCount, outListValue );
            }
            return true;
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const vector<float32>&    listLayer = getNumberList( _layersParam );
            const vector<FloatCurve>& listCurve = getParamValue( _layerCurveParam )._listCurve;
            if ( listLayer.size() < kLayerStride )
                return point._position;
            using shadermath::MeshModifierMath;
            const shadermath::ModifierAxisPoint size   = context.toAxisPoint( context._bounds.getSize() );
            const shadermath::ModifierAxisPoint lower  = context.toAxisPoint( context._bounds._min );
            const shadermath::ModifierAxisPoint origin = context.toAxisPoint( point._position );
            const float32                       ratioU = MeshModifierMath::computeSculptLayerRatio( origin._u, lower._u, size._u );
            const float32                       ratioV = MeshModifierMath::computeSculptLayerRatio( origin._v, lower._v, size._v );

            float32 height = 0.0f;
            for ( size_t index = 0; index + kLayerStride <= listLayer.size(); index += kLayerStride )
            {
                const float32 radius   = listLayer[index + 2];
                const float32 distance = MeshModifierMath::computeSculptLayerDistance( ratioU, ratioV, listLayer[index], listLayer[index + 1], radius );
                height                 = MeshModifierMath::addSculptLayerHeight( height, radius, distance, listLayer[index + 3], evaluateLayerCurve( listCurve, index / kLayerStride, distance ) );
            }
            return context.fromAxisPoint( MeshModifierMath::addScaled( origin, context.toAxisPoint( point._normal ), height ) );
        }

    private:
        /** @brief 층 @p layer 의 낙하 곡선을 @p x 에서 잰 값입니다. 자기 곡선이 없는 층은 공용 Shape 곡선입니다(GPU 표본 싣기와 CPU 변형이 같은 값을 쓴다). */
        float32 evaluateLayerCurve( const vector<FloatCurve>& listCurve, size_t layer, float32 x ) const
        {
            const bool bOwnCurve = layer < listCurve.size() && listCurve[layer]._listKey.empty() == false;
            return bOwnCurve ? *listCurve[layer].evaluate( x ) : evaluateCurve( _shapeParam, x ); // bOwnCurve 가 키를 확인했다
        }

    private:
        uint32 _shapeParam;
        uint32 _layersParam;
        uint32 _layerCurveParam;
    };

    SW_MESH_MODIFIER( CurveSculptLayeredModifier, "curvesculptlayered", "Curve Sculpt Layered", "Curve", SW_MODIFIER_CURVESCULPTLAYERED );
} // namespace sw::editor
