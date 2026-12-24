/**
 * @file PathDeformModifier.cpp
 * @brief 스플라인 경로를 따라 정점을 놓는 모디파이어(Path Deform · World Path Deform · Rope Deform)입니다.
 * @details Path Deform 은 경로를 자기 오브젝트 공간 좌표로 읽어 메시가 제자리에서 휘고, World Path Deform 은 경로 표본을 월드 → 모디파이어 공간으로 옮겨
 *          메시가 월드에 놓인 경로 위로 간다(언리얼 Spline Mesh · 3ds Max Path Deform 처럼 경로 공간만 다른 같은 사상이라 등록 id 만 나눈다). Rope Deform 은
 *          주축 비율 t(상자 아래 0 · 위 1)를 경로 비율로 보고 단면을 반경 배율 × 반경 곡선(t) 로 키운다.
 *
 *          경로 프레임은 회전 최소화 프레임(rotation-minimizing frame, 이중 반사법)이다 — 시작점 프레임만 접선과 고정 기준 축으로 정하고 경로를 촘촘히
 *          표본해 법선을 전파한다. 평면 · 직선 경로에서는 고정 기준 축 프레임과 같고 3D 경로에서 단면이 뒤집히지 않는다. 곡선은 `applyToMesh` 마다 한 번
 *          이름으로 찾고(단일 스레드) 정점 루프는 곡선과 표를 읽기만 한다. `deformPoint` 를 직접 부르면 그때 찾고 고정 기준 축 프레임을 쓴다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"
#include "Game/Framework/Runtime/World/Spline/SplinePath.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식 · 호 길이 감기(GPU mesh_modifier.hlsli 와 한 벌)

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    /**
     * @class PathFollowModifier
     * @brief 경로 참조 하나를 따라 정점을 놓는 모디파이어의 바탕입니다. 경로 참조가 비었거나 곡선을 못 찾으면 항등입니다.
     * @details 파생은 자기 칸과 `deformPoint`(주축 좌표 → 호 길이 · 단면 좌표)만 정한다. 경로 칸은 늘 첫 매개변수다(바탕 생성자가 먼저 돈다 —
     *          저장된 스택 · GPU 매개변수 순서가 그대로다).
     */
    class PathFollowModifier : public MeshModifier
    {
    public:
        /** @brief 경로 표본을 모디파이어 공간으로 옮기는 방식입니다. */
        ENUM()
        enum class PathSpace : uint8
        {
            PathLocal, ///< 경로 오브젝트 자신의 공간 좌표를 모디파이어 공간 좌표로 본다(메시는 제자리에서 경로 모양으로 휜다)
            World,     ///< 월드 좌표를 모디파이어 공간으로 옮긴다(메시가 월드의 경로 위로 간다)
        };

        /**
         * @brief 경로 표본(위치 · 접선 · 단면 축)을 싣는다 - 경로 참조는 CPU 만 풀 수 있어서 GPU 는 표만 읽는다.
         * @details 앞에 float4 하나(x = 얻었다 1 · 못 얻었다 0, y = 경로 길이)가 붙고, 얻었을 때만 표본이 뒤따른다. 표본 하나 = float4 셋(위치 · 단위 접선 · 단면 축 V, xyz),
         *          `kGPUPathSegmentCount + 1` 개 - CPU 가 쓰는 것과 같은 회전 최소화 프레임 표다. 셰이더는 호 길이 비율로 이웃 표본을 선형 보간하고 접선에 V 를 다시
         *          직교화한다(CPU 는 스플라인을 정확히 표본하고 바로 앞 표본에서 한 걸음 옮긴다 - 차이는 곡률이 큰 곳에서 표본 간격 제곱 정도다).
         *          못 얻으면 셰이더가 항등으로 둔다(CPU 와 같다).
         */
        bool packGPUInputs( const MeshModifierContext& context, vector<float4>& outListValue ) const final
        {
            PathFrameCache cache;
            cache.populate( context, getText( _pathParam ), _space );
            if ( cache._listPosition.empty() )
            {
                outListValue.push_back( float4{ 0.0f, 0.0f, 0.0f, 0.0f } );
                return true;
            }
            outListValue.push_back( float4{ 1.0f, cache._length, 0.0f, 0.0f } );
            for ( size_t index = 0; index < cache._listPosition.size(); ++index )
            {
                outListValue.push_back( float4{ cache._listPosition[index]._x, cache._listPosition[index]._y, cache._listPosition[index]._z, 0.0f } );
                outListValue.push_back( float4{ cache._listTangent[index]._x, cache._listTangent[index]._y, cache._listTangent[index]._z, 0.0f } );
                outListValue.push_back( float4{ cache._listAxisV[index]._x, cache._listAxisV[index]._y, cache._listAxisV[index]._z, 0.0f } );
            }
            return true;
        }

        /** @brief 곡선 찾기 · 프레임 표 만들기를 한 번 하고(단일 스레드) 기본 정점 루프를 돈다 — 정점 루프는 읽기만 한다. */
        void applyToMesh( MeshModifierMesh& inoutMesh, const MeshModifierContext& context ) const final
        {
            _frameCache.populate( context, getText( _pathParam ), _space );
            _bApplying = SW_TRUE;
            MeshModifier::applyToMesh( inoutMesh, context );
            _bApplying = SW_FALSE;
            _frameCache.clear();
        }

    protected:
        /**
         * @param space 경로를 읽는 공간(자기 공간 · 월드)
         * @param pPathTooltip 경로 칸의 도움말(수명이 프로그램과 같은 글)
         */
        PathFollowModifier( PathSpace space, const utf8* pPathTooltip )
            : MeshModifier()
            , _frameCache{
        }
            , _pathParam{ addParam( MeshModifierParamDef{ "Path", MeshModifierParamKind::Reference, { 0.0f, 0.0f }, float3{ 0.0f, 0.0f, 0.0f }, 1, "Spline object" }.withLayout( "Path", pPathTooltip ).withRequiredComponent( "SplineComponent" ) ) },
            _space{ space },
            _bApplying{ SW_FALSE }
        {
        }

        PathSpace getPathSpace() const { return _space; }

        /** @brief 경로 길이입니다. 경로를 못 얻으면 false 입니다(파생은 원래 점을 둔다). */
        [[nodiscard]] bool tryGetPathLength( const MeshModifierContext& context, float32& outLength ) const
        {
            PathFrameCache        resolved;
            const PathFrameCache* pPath = findPath( context, resolved );
            if ( pPath == nullptr )
                return false;
            outLength = pPath->_length;
            return true;
        }

        /**
         * @brief 경로 위 호 길이 @p distance 자리에 단면 좌표 (u, v) 를 놓은 점입니다. 경로 밖은 끝 접선을 따라 곧게 잇고, 경로를 못 얻으면 @p point 의 자리입니다.
         */
        float3 placeOnPath( const MeshModifierPoint& point, const MeshModifierContext& context, float32 length, float32 distance, bool bLoop, float32 coordU, float32 coordV ) const
        {
            PathFrameCache        resolved;
            const PathFrameCache* pPath = findPath( context, resolved );
            if ( pPath == nullptr )
                return point._position;
            const float32 along   = shadermath::MeshModifierMath::computePathAlong( distance, length, bLoop );
            const float32 clamped = MathUtil::clamp( along, 0.0f, length );
            float3        position{ 0.0f, 0.0f, 0.0f };
            float3        tangent{ 0.0f, 1.0f, 0.0f };
            pPath->sample( clamped / length, position, tangent );
            float3 axisU{ 1.0f, 0.0f, 0.0f };
            float3 axisV{ 0.0f, 0.0f, 1.0f };
            if ( pPath->_listAxisV.empty() )
                makeFrame( tangent, context._axisIndex, axisU, axisV );
            else
                pPath->findFrame( clamped / length, position, tangent, axisU, axisV );
            return position + tangent * ( along - clamped ) + axisU * coordU + axisV * coordV;
        }

    private:
        /** @brief 찾은 곡선과, 그 곡선을 같은 비율 간격으로 표본한 회전 최소화 프레임 표입니다. */
        struct PathFrameCache
        {
            static constexpr uint32 kSegmentCount = MeshModifier::kGPUPathSegmentCount; ///< 표본 구간 수(표본은 하나 더). GPU 표와 같은 수다

            MeshModifierCurve _curve{};
            vector<float3>    _listPosition;
            vector<float3>    _listTangent;
            vector<float3>    _listAxisU;
            vector<float3>    _listAxisV;
            float4x4          _worldToSpace{}; ///< 월드 → 표본 좌표. 경로 자기 공간이면 경로 오브젝트 월드 행렬의 역
            float32           _length{ 0.0f };

            /** @brief 이름으로 곡선을 찾습니다(프레임 표는 만들지 않는다). 참조가 비었거나 곡선이 없거나 길이가 0 이면 false 입니다. */
            [[nodiscard]] bool resolve( const MeshModifierContext& context, const string& reference, PathSpace space )
            {
                const IMeshModifierInputs* pInputs = context.getInputs();
                if ( pInputs == nullptr || reference.empty() )
                    return false;
                const optional<MeshModifierCurve> curve = pInputs->findCurve( reference );
                if ( curve.has_value() == false )
                    return false;
                const float32 length = curve->_pPath->getLength();
                if ( MathUtil::isFinite( length ) == false || length <= MathUtil::kEpsilon )
                    return false;
                _curve        = *curve;
                _length       = length;
                _worldToSpace = space == PathSpace::World ? context._worldToModifier : _curve._world.inverse();
                return true;
            }

            void populate( const MeshModifierContext& context, const string& reference, PathSpace space )
            {
                clear();
                if ( resolve( context, reference, space ) == false )
                    return;
                _listPosition.reserve( kSegmentCount + 1 );
                _listTangent.reserve( kSegmentCount + 1 );
                for ( uint32 index = 0; index <= kSegmentCount; ++index )
                {
                    float3 position{ 0.0f, 0.0f, 0.0f };
                    float3 tangent{ 0.0f, 1.0f, 0.0f };
                    sample( static_cast<float32>( index ) / static_cast<float32>( kSegmentCount ), position, tangent );
                    _listPosition.push_back( position );
                    _listTangent.push_back( tangent );
                }
                computeRotationMinimizingFrames( _listPosition, _listTangent, context._axisIndex, _listAxisU, _listAxisV );
            }

            void clear()
            {
                _curve = MeshModifierCurve{};
                _listPosition.clear();
                _listTangent.clear();
                _listAxisU.clear();
                _listAxisV.clear();
            }

            /** @brief 곡선을 비율 [0,1] 에서 표본해 표본 좌표의 위치 · 단위 접선을 냅니다. `resolve` 가 성공한 뒤에만 부릅니다. */
            void sample( float32 fraction, float3& outPosition, float3& outTangent ) const
            {
                // 에디터에서는 월드 경로가 얼려 있지 않을 수 있어 로컬 경로를 오브젝트 월드 변환으로 옮긴다
                const SplineSample point         = _curve._pPath->sampleAtFraction( MathUtil::saturate( fraction ) );
                const float3       worldPosition = float3::transform( point._position, _curve._world );
                const float3       worldTangent  = ( float3::transformVector( point._tangent, _curve._world ) ).normalizeOr( point._tangent, MathUtil::kEpsilon );
                outPosition                      = float3::transform( worldPosition, _worldToSpace );
                outTangent                       = ( float3::transformVector( worldTangent, _worldToSpace ) ).normalizeOr( float3::UnitY, MathUtil::kEpsilon );
            }

            /** @brief 비율 @p fraction 의 (위치, 접선) 에 맞는 프레임을 바로 앞 표본에서 한 걸음 옮겨 냅니다. */
            void findFrame( float32 fraction, const float3& position, const float3& tangent, float3& outAxisU, float3& outAxisV ) const
            {
                const float32 scaled = MathUtil::saturate( fraction ) * static_cast<float32>( kSegmentCount );
                const size_t  index  = MathUtil::min( static_cast<size_t>( MathUtil::max( MathUtil::floor( scaled ), 0.0f ) ), _listAxisV.size() - 1 );
                transportFrame( _listPosition[index], _listTangent[index], _listAxisV[index], position, tangent, outAxisU, outAxisV );
            }
        };

        /** @brief `applyToMesh` 안이면 그때 채운 표를, 밖(직접 `deformPoint`)이면 @p outResolved 에 곡선만 찾아 냅니다. 못 찾으면 nullptr 입니다. */
        const PathFrameCache* findPath( const MeshModifierContext& context, PathFrameCache& outResolved ) const
        {
            if ( _bApplying )
                return _frameCache._curve._pPath != nullptr ? &_frameCache : nullptr;
            return outResolved.resolve( context, getText( _pathParam ), _space ) ? &outResolved : nullptr;
        }

        /** @brief 접선에 수직인 두 축을 만듭니다. 접선이 주축이면 결과는 (주축 다음 축, 그다음 축)이라 곧은 경로에서 항등 프레임이 됩니다. */
        static void makeFrame( const float3& tangent, uint32 axisIndex, float3& outAxisU, float3& outAxisV )
        {
            float3 reference{ 0.0f, 0.0f, 0.0f };
            MeshModifier::setComponent( reference, ( axisIndex + 2 ) % 3, 1.0f );
            float3 projected = reference - tangent * reference.dot( tangent );
            if ( projected.getLength() > MathUtil::kCoarseEpsilon )
            {
                outAxisV = projected.normalize();
                outAxisU = ( outAxisV.cross( tangent ) ).normalizeOr( float3::UnitX, MathUtil::kEpsilon );
                return;
            }
            float3 fallback{ 0.0f, 0.0f, 0.0f };
            MeshModifier::setComponent( fallback, ( axisIndex + 1 ) % 3, 1.0f );
            projected = fallback - tangent * fallback.dot( tangent );
            outAxisU  = projected.normalizeOr( float3::UnitX, MathUtil::kEpsilon );
            outAxisV  = ( tangent.cross( outAxisU ) ).normalizeOr( float3::UnitZ, MathUtil::kEpsilon );
        }

        /**
         * @brief 이중 반사법 한 걸음 — (위치, 접선, 축 V) 프레임을 다음 (위치, 접선) 으로 옮깁니다. 축 U 는 V × 접선입니다.
         * @details Wang 외(2008) "Computation of Rotation Minimizing Frames". 첫 반사는 두 점을 잇는 선분에 수직인 평면, 둘째 반사는 접선을 맞추는 평면이다.
         *          두 점이 겹치거나 접선이 같으면 그 반사를 건너뛴다. 끝에 V 를 접선에 수직으로 다시 맞춘다(반올림 누적 방지).
         */
        static void transportFrame( const float3& fromPosition, const float3& fromTangent, const float3& fromAxisV, const float3& toPosition, const float3& toTangent,
                                    float3& outAxisU, float3& outAxisV )
        {
            constexpr float32 kMinSquared = 1e-12f;
            float3            axisV       = fromAxisV;
            float3            tangent     = fromTangent;
            const float3      chord       = toPosition - fromPosition;
            const float32     chordSq     = chord.dot( chord );
            if ( chordSq > kMinSquared )
            {
                axisV   = axisV - chord * ( 2.0f * chord.dot( axisV ) / chordSq );
                tangent = tangent - chord * ( 2.0f * chord.dot( tangent ) / chordSq );
            }
            const float3  turn   = toTangent - tangent;
            const float32 turnSq = turn.dot( turn );
            if ( turnSq > kMinSquared )
                axisV = axisV - turn * ( 2.0f * turn.dot( axisV ) / turnSq );
            outAxisV = ( axisV - toTangent * axisV.dot( toTangent ) ).normalizeOr( fromAxisV, MathUtil::kEpsilon );
            outAxisU = ( outAxisV.cross( toTangent ) ).normalizeOr( float3::UnitX, MathUtil::kEpsilon );
        }

        /** @brief 표본 (위치, 단위 접선) 목록을 따라 회전 최소화 프레임을 전파합니다. 첫 프레임은 `makeFrame` 이고 두 목록의 크기는 같습니다. */
        static void computeRotationMinimizingFrames( const vector<float3>& listPosition, const vector<float3>& listTangent, uint32 axisIndex, vector<float3>& outListAxisU,
                                                     vector<float3>& outListAxisV )
        {
            const size_t count = listPosition.size();
            outListAxisU.assign( count, float3{ 1.0f, 0.0f, 0.0f } );
            outListAxisV.assign( count, float3{ 0.0f, 0.0f, 1.0f } );
            if ( count == 0 )
                return;
            makeFrame( listTangent[0], axisIndex, outListAxisU[0], outListAxisV[0] );
            for ( size_t index = 1; index < count; ++index )
            {
                transportFrame( listPosition[index - 1], listTangent[index - 1], outListAxisV[index - 1], listPosition[index], listTangent[index], outListAxisU[index],
                                outListAxisV[index] );
            }
        }

    private:
        mutable PathFrameCache _frameCache; ///< `applyToMesh` 동안만 채워지는 곡선 · 프레임 표
        uint32                 _pathParam;
        PathSpace              _space;
        mutable uint8          _bApplying : 1;
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 경로 따라 휘기입니다. 자기 공간 경로면 시작 자리가 경로 길이에 대한 비율이고, 월드 경로면 거리(m)다. */
    class PathDeformModifier final : public PathFollowModifier
    {
    public:
        explicit PathDeformModifier( PathSpace space = PathSpace::PathLocal )
            : PathFollowModifier( space, space == PathSpace::World ? "Spline object the mesh follows, read in world space"
                                                                   : "Spline object the mesh follows, read in its own local space" )
            , _stretchParam{
                  addParam( MeshModifierParamDef{ "Stretch", MeshModifierParamKind::Float, kStretchRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withLayout( "Path", "Scale of the mesh length along the path" ) )
        },
            _startParam{ addParam( makeStartParam( space ) ) },
            _rotateParam{ addParam( MeshModifierParamDef{ "Rotate", MeshModifierParamKind::Float, kAngleRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Orientation", "Roll of the mesh around the path", "deg" ) ) },
            _twistParam{ addParam( MeshModifierParamDef{ "Twist", MeshModifierParamKind::Float, kMultiTurnRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Orientation", "Extra roll added along the path", "deg" ) ) },
            _loopParam{ addParam( MeshModifierParamDef{ "Loop", MeshModifierParamKind::Bool, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Path", "Wrap around when the mesh runs past the path ends" ) ) }
        {
        }

        const utf8* getDescription() const override
        {
            return getPathSpace() == PathSpace::World ? "Moves the mesh onto a spline placed in the world and bends it along it."
                                                      : "Bends the mesh in place along the shape of a spline.";
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            float32 length = 0.0f;
            if ( tryGetPathLength( context, length ) == false )
                return point._position;
            const float32                       height   = MeshModifier::getComponent( point._position, context._axisIndex ) - context.getAxisLowerBound();
            const bool                          bMeters  = getPathSpace() == PathSpace::World;
            const float32                       distance = shadermath::MeshModifierMath::computePathDistance( height, getFloat( _stretchParam ), getFloat( _startParam ), length, bMeters );
            const shadermath::ModifierAxisPoint rolled   = shadermath::MeshModifierMath::applyPathRoll( context.toAxisPoint( point._position ), getFloat( _rotateParam ), getFloat( _twistParam ),
                                                                                                        context.getAxisFraction( point._position ) );
            return placeOnPath( point, context, length, distance, getBool( _loopParam ), rolled._u, rolled._v );
        }

    private:
        static MeshModifierParamDef makeStartParam( PathSpace space )
        {
            if ( space == PathSpace::World )
            {
                return MeshModifierParamDef{
                    "Distance", MeshModifierParamKind::Float, kSignedDistanceRange, float3{ 0.0f, 0.0f, 0.0f }
                }
                    .withLayout( "Path", "Slide the mesh along the path by a distance", "m" );
            }
            return MeshModifierParamDef{
                "Offset",
                MeshModifierParamKind::Float,
                { -1.0f, 1.0f },
                float3{ 0.0f, 0.0f, 0.0f }
            }
                .withLayout( "Path", "Slide the mesh along the path (fraction of path length)" );
        }

    private:
        uint32 _stretchParam;
        uint32 _startParam;
        uint32 _rotateParam;
        uint32 _twistParam;
        uint32 _loopParam;
    };
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 밧줄 감기입니다. 메시를 경로 전체 길이에 맞춰 늘여 반경 있는 밧줄 · 튜브로 감는다. 경로는 월드에서 읽는다. */
    class RopeDeformModifier final : public PathFollowModifier
    {
    public:
        RopeDeformModifier()
            : PathFollowModifier( PathSpace::World, "Spline object the rope follows" )
            , _radiusParam{
                  addParam( MeshModifierParamDef{ "Radius", MeshModifierParamKind::Float, kAmountRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withRange( ModifierRangeKind::Radius )
                                .withLayout( "Shape", "Cross-section scale of the rope" ) )
        },
            _radiusCurveParam{ addParam( MeshModifierParamDef{ "Radius Curve", MeshModifierParamKind::Curve, kFactorRange, float3{ 1.0f, 1.0f, 0.0f } }.withLayout( "Shape", "Radius multiplier along the rope (0 = start, 1 = end)" ) ) },
            _startParam{ addParam( MeshModifierParamDef{ "Start", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Range", "Start of the rope along the path (0 = path start)" ) ) },
            _endParam{ addParam( MeshModifierParamDef{ "End", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Range", "End of the rope along the path (1 = path end)" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Stretches the mesh over the whole length of a spline as a rope or tube."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            float32 length = 0.0f;
            if ( tryGetPathLength( context, length ) == false )
                return point._position;
            const float32                       fraction = context.getAxisFraction( point._position );
            const float32                       along    = shadermath::MeshModifierMath::computeRopeDistance( getFloat( _startParam ), getFloat( _endParam ), fraction, length );
            const float32                       scale    = getFloat( _radiusParam ) * evaluateCurve( _radiusCurveParam, MathUtil::saturate( fraction ) );
            const shadermath::ModifierAxisPoint section  = context.toAxisPoint( point._position );
            return placeOnPath( point, context, length, along, false, section._u * scale, section._v * scale );
        }

    private:
        uint32 _radiusParam;
        uint32 _radiusCurveParam;
        uint32 _startParam;
        uint32 _endParam;
    };
} // namespace sw::editor

namespace sw::editor
{
    namespace
    {
        unique_ptr<MeshModifier> createWorldPathDeform()
        {
            return make_unique<PathDeformModifier>( PathFollowModifier::PathSpace::World );
        }
    } // namespace

    SW_MESH_MODIFIER( PathDeformModifier, "pathdeform", "Path Deform", "Path", SW_MODIFIER_PATHDEFORM );
    SW_MESH_MODIFIER_PRESET( WorldPathDeform, "worldpathdeform", "World Path Deform", "Path", &createWorldPathDeform, SW_MODIFIER_WORLDPATHDEFORM );
    SW_MESH_MODIFIER( RopeDeformModifier, "ropedeform", "Rope Deform", "Path", SW_MODIFIER_ROPEDEFORM );
} // namespace sw::editor

#include "PathDeformModifier.cpp.gen.inl"
