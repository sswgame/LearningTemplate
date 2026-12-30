/**
 * @file CurveSculptModifier.cpp
 * @brief 곡선으로 모양을 정하는 모디파이어(메뉴 Curve)입니다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /**
     * @brief 주축에서 떨어진 거리를 곡선 높이로 읽어 법선 방향으로 미는 조각 모디파이어입니다.
     * @details r = 수직 평면 거리 / 상자 수직 반폭(큰 쪽), [0,1] 로 자름. 변위 = 세기 × 곡선(r). 기본 곡선이 0 이라 항등이다.
     */
    class CurveSculptModifier final : public MeshModifier
    {
    public:
        CurveSculptModifier()
            : MeshModifier()
            , _curveParam{
                  addParam( MeshModifierParamDef{ "Curve", MeshModifierParamType::Curve, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Sculpt", "Push height by distance from the main axis (0 = axis, 1 = bounds edge)" ) )
        },
            _strengthParam{ addParam( MeshModifierParamDef{ "Strength", MeshModifierParamType::Float, kSignedAmountRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Sculpt", "Multiplier applied to the curve height" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Pushes points along their normals by a curve of their distance from the main axis."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const shadermath::ModifierAxisPoint size   = context.toAxisPoint( context._bounds.getSize() );
            const shadermath::ModifierAxisPoint offset = context.toAxisPoint( point._position - context._bounds.getCenter() );
            const float32                       ratio  = shadermath::MeshModifierMath::computeSculptRatio( offset._u, offset._v, size._u, size._v );
            return context.fromAxisPoint( shadermath::MeshModifierMath::addScaled( context.toAxisPoint( point._position ), context.toAxisPoint( point._normal ),
                                                                                   getFloat( _strengthParam ) * evaluateCurve( _curveParam, ratio ) ) );
        }

    private:
        uint32 _curveParam;
        uint32 _strengthParam;
    };

    SW_GAME_MESH_MODIFIER( CurveSculptModifier, "curvesculpt", "Curve Sculpt", "Curve", SW_MODIFIER_CURVE_SCULPT );

    /**
     * @brief 곡선 조각 층 여러 개(목록)를 겹쳐 법선 방향으로 미는 모디파이어입니다.
     * @details 층 하나 = (u, v, 반경, 높이, 곡선 id). u, v, 반경은 상자 수직 평면 비율 [0,1] 좌표이고, 층 중심에서의 거리 d / 반경 이 1 보다 작으면
     *          높이 × 모양 곡선(d / 반경) 을 더한다. 곡선 id 는 층이 쓰는 모양 곡선이다 — 0 은 "Shape", 나머지는 그 id 를 든 "Layer Curves" 항목이고
     *          그 항목에 키가 없으면 "Shape" 다. 자리가 아니라 id 로 가리키므로 층이나 곡선의 차례를 바꾸거나 다른 곡선을 지워도 모양이 그대로이고, 여러 층이 곡선 하나를 나눠 쓴다.
     *          쓰던 곡선을 지우면 그 층은 0 으로 돌아간다. 목록이 비면 항등이다.
     */
    class CurveSculptLayeredModifier final : public MeshModifier
    {
    public:
        static constexpr float32 kMaxLayerCount = 64.0f; ///< "Layers" 행과 "Layer Curves" 항목 수 상한

        /** @brief Layers 표의 열 — u · v · 반경 · 높이 · 곡선 id(원소 5 개). */
        static constexpr MeshModifierListColumn kArrColumn[] = {
            { "U", MeshModifierListColumnType::Float },
            { "V", MeshModifierListColumnType::Float },
            { "Radius", MeshModifierListColumnType::Float },
            { "Height", MeshModifierListColumnType::Float },
            { "Curve", MeshModifierListColumnType::CurveID, "Shape" },
        };
        static constexpr size_t kLayerStride  = MeshModifierListColumn::computeStride( kArrColumn );
        static constexpr size_t kCurveElement = kLayerStride - 1; ///< 층에서 곡선 id 의 자리(마지막 열)

        CurveSculptLayeredModifier()
            : MeshModifier()
            , _shapeParam{
                  addParam( MeshModifierParamDef{ "Shape", MeshModifierParamType::Curve, kSignedFactorRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withLayout( "Sculpt", "Falloff profile shared by every layer" ) )
        },
            _layersParam{ addParam( MeshModifierParamDef{ "Layers", MeshModifierParamType::NumberList, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f }, static_cast<uint32>( kLayerStride ), "u v radius height curve" }.withLayout( "Layers", "One row per layer: center (U, V), radius and height in bounds fractions, and the falloff curve (Shape or a Layer Curves entry)" ).withColumns( kArrColumn ) ) },
            _layerCurveParam{ addParam( MeshModifierParamDef{ "Layer Curves", MeshModifierParamType::CurveList, { 0.0f, kMaxLayerCount }, float3{ 0.0f, 0.0f, 0.0f }, 1, "falloff curves the layers pick by id" }.withLayout( "Layers", "Extra falloff curves; a layer picks one in its Curve column. Removing a curve returns its layers to the Shape curve" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Stacks several curve-shaped bumps pushed along the normals."; }

        /** @brief 지운 곡선을 들고 있는 층을 0(Shape)으로 돌립니다. 지운 id 를 새 곡선이 다시 받아도 옛 층이 그 곡선을 가리키지 않는다. */
        void onParamsChanged() override
        {
            const vector<MeshModifierCurveItem>& listCurve = getParamValue( _layerCurveParam )._listCurve;
            vector<float32>                      listLayer = getNumberList( _layersParam );
            for ( size_t index = kCurveElement; index < listLayer.size(); index += kLayerStride )
            {
                if ( MeshModifierCurveItem::findCurve( listCurve, toCurveID( listLayer[index] ) ) == nullptr )
                    listLayer[index] = 0.0f;
            }
            setNumberList( _layersParam, listLayer );
        }

        /**
         * @brief 층마다 낙하 곡선 표본을 싣는다(층 하나 = float4 8 개). id 가 0 인 층은 공용 Shape 곡선을 싣는다 - 셰이더는 id 를 읽지 않고 층을 한 모양으로 읽는다.
         * @details 층 표(Layers)는 기본 매개변수 배치가 고정 매개변수 뒤에 싣는다(항목 수 · 원소 · 평탄한 값). 이 곡선들은 그 뒤에 항목 수만큼 이어 붙는다.
         */
        bool packGPUInputs( const MeshModifierContext& /*context*/, vector<float4>& outListValue ) const override
        {
            const vector<float32>&               listLayer = getNumberList( _layersParam );
            const vector<MeshModifierCurveItem>& listCurve = getParamValue( _layerCurveParam )._listCurve;
            for ( size_t index = 0; index + kLayerStride <= listLayer.size(); index += kLayerStride )
            {
                float32 arrSample[kGPUCurveSampleCount];
                for ( uint32 sample = 0; sample < kGPUCurveSampleCount; ++sample )
                {
                    arrSample[sample] = evaluateLayerCurve( listCurve, listLayer[index + kCurveElement], static_cast<float32>( sample ) / static_cast<float32>( kGPUCurveSampleCount - 1 ) );
                }
                packFloats( arrSample, kGPUCurveSampleCount, outListValue );
            }
            return true;
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const vector<float32>&               listLayer = getNumberList( _layersParam );
            const vector<MeshModifierCurveItem>& listCurve = getParamValue( _layerCurveParam )._listCurve;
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
                height                 = MeshModifierMath::addSculptLayerHeight( height, radius, distance, listLayer[index + 3], evaluateLayerCurve( listCurve, listLayer[index + kCurveElement], distance ) );
            }
            return context.fromAxisPoint( MeshModifierMath::addScaled( origin, context.toAxisPoint( point._normal ), height ) );
        }

    private:
        /** @brief 수 목록에 든 곡선 id 를 읽습니다. id 는 항목 수 상한(`kMaxLayerCount`) 이하라 float32 에 그대로 담긴다. */
        static uint32 toCurveID( float32 value ) { return static_cast<uint32>( MathUtil::roundToInt<int32>( value ) ); }

        /** @brief 층이 가리키는 곡선(@p curveID, 0 = 공용 Shape)을 @p x 에서 잰 값입니다. 가리킨 곡선에 키가 없으면 공용 Shape 곡선입니다(GPU 표본 싣기와 CPU 변형이 같은 값을 쓴다). */
        float32 evaluateLayerCurve( const vector<MeshModifierCurveItem>& listCurve, float32 curveID, float32 x ) const
        {
            const FloatCurve*       pCurve = MeshModifierCurveItem::findCurve( listCurve, toCurveID( curveID ) );
            const optional<float32> value  = pCurve != nullptr ? pCurve->evaluate( x ) : nullopt;
            return value.has_value() ? *value : evaluateCurve( _shapeParam, x );
        }

    private:
        uint32 _shapeParam;
        uint32 _layersParam;
        uint32 _layerCurveParam;
    };

    SW_GAME_MESH_MODIFIER( CurveSculptLayeredModifier, "curvesculptlayered", "Curve Sculpt Layered", "Curve", SW_MODIFIER_CURVE_SCULPT_LAYERED );

    /**
     * @brief 주축 위 위치를 곡선 두 개(변위 · 단면 배율)로 읽어 정점을 옮기는 모디파이어입니다.
     * @details t = 주축 비율(상자 아래 0 · 위 1, [0,1] 로 자름). 주축에 수직인 두 성분 (u, v) 를 배율 곡선(t) 로 키우고,
     *          수직 평면 안의 방향(방향 각)으로 양 × 변위 곡선(t) 만큼 민다. 기본 변위 곡선 0 · 배율 곡선 1 이면 항등이다.
     */
    class CurveDeformModifier final : public MeshModifier
    {
    public:
        CurveDeformModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamType::Float, kSignedAmountRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withLayout( "Deform", "Overall strength of the curve displacement" ) )
        },
            _directionParam{ addParam( MeshModifierParamDef{ "Direction", MeshModifierParamType::Float, kDirectionRange, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeType::Direction ).withLayout( "Deform", "Direction of the displacement, around the main axis", "deg" ) ) },
            _displaceCurveParam{ addParam( MeshModifierParamDef{ "Displace Curve", MeshModifierParamType::Curve, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Curves", "Sideways displacement along the main axis (0 = bottom, 1 = top)" ) ) },
            _scaleCurveParam{ addParam( MeshModifierParamDef{ "Scale Curve", MeshModifierParamType::Curve, kFactorRange, float3{ 1.0f, 1.0f, 0.0f } }.withLayout( "Curves", "Cross-section scale along the main axis (0 = bottom, 1 = top)" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Displaces and scales the mesh cross-section along its main axis using curves."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const float32 fraction = MathUtil::saturate( context.getAxisFraction( point._position ) );
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyCurveDeform( context.toAxisPoint( point._position ), evaluateCurve( _scaleCurveParam, fraction ),
                                                                                          getFloat( _amountParam ) * evaluateCurve( _displaceCurveParam, fraction ), getFloat( _directionParam ) ) );
        }

    private:
        uint32 _amountParam;
        uint32 _directionParam;
        uint32 _displaceCurveParam;
        uint32 _scaleCurveParam;
    };

    SW_GAME_MESH_MODIFIER( CurveDeformModifier, "curvedeform", "Curve Deform", "Curve", SW_MODIFIER_CURVE_DEFORM );

    /**
     * @brief 3차 베지어 곡선(제어점 넷, 모디파이어 공간)으로 반경 안의 정점을 끌어당기는 모디파이어입니다.
     * @details 곡선을 kModifierBezierSegmentCount 개 선분으로 나눠 가장 가까운 점 q 를 찾고, 거리 d 가 반경보다 작으면
     *          w = 세기 × (1 - d / 반경)^감쇠 만큼 q 쪽으로 섞는다. 세기 기본값 0 이면 항등이다.
     */
    class BezierAttractorModifier final : public MeshModifier
    {
    public:
        BezierAttractorModifier()
            : MeshModifier()
            , _point0Param{
                  addParam( MeshModifierParamDef{ "Point 0", MeshModifierParamType::Vector3, kPositionRange, float3{ 0.0f, -1.0f, 0.0f } }
                                .withLayout( "Curve", "Start point of the Bezier curve" ) )
        },
            _point1Param{ addParam( MeshModifierParamDef{ "Point 1", MeshModifierParamType::Vector3, kPositionRange, float3{ 1.0f, -kDefaultHandleOffset, 0.0f } }.withLayout( "Curve", "First control point of the Bezier curve" ) ) },
            _point2Param{ addParam( MeshModifierParamDef{ "Point 2", MeshModifierParamType::Vector3, kPositionRange, float3{ -1.0f, kDefaultHandleOffset, 0.0f } }.withLayout( "Curve", "Second control point of the Bezier curve" ) ) },
            _point3Param{ addParam( MeshModifierParamDef{ "Point 3", MeshModifierParamType::Vector3, kPositionRange, float3{ 0.0f, 1.0f, 0.0f } }.withLayout( "Curve", "End point of the Bezier curve" ) ) },
            _strengthParam{ addParam( MeshModifierParamDef{ "Strength", MeshModifierParamType::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Attraction", "How far points are pulled toward the curve (1 = onto it)" ) ) },
            _radiusParam{ addParam( MeshModifierParamDef{ "Radius", MeshModifierParamType::Float, kWavelengthRange, float3{ 1.0f, 0.0f, 0.0f } }.withRange( ModifierRangeType::Radius ).withLayout( "Attraction", "Distance from the curve within which points are attracted", "m" ) ) },
            _falloffParam{ addParam( MeshModifierParamDef{ "Falloff", MeshModifierParamType::Float, kFalloffExponentRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Attraction", "Exponent shaping how the pull fades with distance" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Pulls points within a radius toward a cubic Bezier curve."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& ) const override
        {
            const shadermath::ModifierAxisPoint position = MeshModifier::toFreePoint( point._position );
            const shadermath::ModifierAxisPoint closest  = shadermath::MeshModifierMath::findClosestOnBezier(
                position, MeshModifier::toFreePoint( getVector3( _point0Param ) ), MeshModifier::toFreePoint( getVector3( _point1Param ) ),
                MeshModifier::toFreePoint( getVector3( _point2Param ) ), MeshModifier::toFreePoint( getVector3( _point3Param ) ) );
            const float32 distance = ( MeshModifier::fromFreePoint( closest ) - point._position ).getLength();
            return MeshModifier::fromFreePoint(
                shadermath::MeshModifierMath::applyAttractor( position, closest, distance, getFloat( _strengthParam ), getFloat( _radiusParam ), getFloat( _falloffParam ) ) );
        }

    private:
        static constexpr float32                kDefaultHandleOffset = 0.33f;          ///< 처음 제어점의 옆 거리(m) — 직선에 가까운 S 곡선
        static constexpr MeshModifierParamRange kFalloffExponentRange{ 0.01f, 10.0f }; ///< 당김이 거리에 따라 줄어드는 지수

    private:
        uint32 _point0Param;
        uint32 _point1Param;
        uint32 _point2Param;
        uint32 _point3Param;
        uint32 _strengthParam;
        uint32 _radiusParam;
        uint32 _falloffParam;
    };

    SW_GAME_MESH_MODIFIER( BezierAttractorModifier, "bezierattractor", "Bezier Attractor", "Curve", SW_MODIFIER_BEZIER_ATTRACTOR );
} // namespace sw::editor
