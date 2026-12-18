/**
 * @file MeshModifier.cpp
 * @brief 메시 모디파이어 공통 틀 — 공간 변환(로컬 · 월드 · 기준 오브젝트), 선택 가중치 섞기, 야코비안 법선, 매개변수 값 저장을 구현합니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"

#include "Core/Log/Logger.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "mesh_modifier_math.hlsli" // 모디파이어 점 변형 식(GPU 실행기 mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    // 공유 식의 켜짐 문턱이 CPU 의 문턱(MathUtil::kEpsilon)과 같아야 GPU 미리보기와 굽기가 같은 점에서 꺼진다.
    static_assert( shadermath::kModifierEpsilon == MathUtil::kEpsilon, "mesh_modifier_math.hlsli 의 kModifierEpsilon 이 MathUtil::kEpsilon 과 다르다" );

    namespace
    {
        struct MeshModifierInternal
        {
            static float3 rotateX( const float3& value, float32 radian )
            {
                const float32 cosValue = MathUtil::cos( radian );
                const float32 sinValue = MathUtil::sin( radian );
                return float3{ value._x, value._y * cosValue - value._z * sinValue, value._y * sinValue + value._z * cosValue };
            }

            static float3 rotateY( const float3& value, float32 radian )
            {
                const float32 cosValue = MathUtil::cos( radian );
                const float32 sinValue = MathUtil::sin( radian );
                return float3{ value._x * cosValue + value._z * sinValue, value._y, -value._x * sinValue + value._z * cosValue };
            }

            static float3 rotateZ( const float3& value, float32 radian )
            {
                const float32 cosValue = MathUtil::cos( radian );
                const float32 sinValue = MathUtil::sin( radian );
                return float3{ value._x * cosValue - value._y * sinValue, value._x * sinValue + value._y * cosValue, value._z };
            }

            /** @brief 행 벡터 규약(v · M) 행렬을 기저 세 개와 평행 이동으로 만듭니다. 행 i 가 기저 i 의 상입니다. */
            static float4x4 makeMatrixFromBasis( const float3& axisX, const float3& axisY, const float3& axisZ, const float3& translation )
            {
                return float4x4{ axisX._x, axisX._y, axisX._z, 0.0f, axisY._x, axisY._y, axisY._z, 0.0f, axisZ._x, axisZ._y, axisZ._z, 0.0f,
                                 translation._x, translation._y, translation._z, 1.0f };
            }

            /** @brief 위치(와 법선)를 행렬로 옮기는 병렬 일입니다. 정점 구간과 그 구간의 위치 · 법선 조각을 받습니다(법선이 없으면 빈 조각). */
            struct TransformJob
            {
                float4x4 _pointMatrix{};
                float4x4 _normalMatrix{};

                void operator()( uint32 start, uint32 end, span<float3> inoutListPosition, span<float3> inoutListNormal ) const
                {
                    for ( uint32 local = 0; local < end - start; ++local )
                    {
                        inoutListPosition[local] = float3::transform( inoutListPosition[local], _pointMatrix );
                        if ( inoutListNormal.empty() == false )
                            inoutListNormal[local] = ( float3::transformVector( inoutListNormal[local], _normalMatrix ) ).normalizeOr( float3::UnitY, MathUtil::kEpsilon );
                    }
                }
            };

            /**
             * @brief 정점마다 `deformPoint` 를 걸고 가중치로 섞고 법선을 야코비안으로 옮기는 병렬 일입니다. 정점끼리 서로 읽지 않으므로 제자리에서 쓴다.
             * @details 구간마다 다른 워커가 돈다 — 쓰는 위치 · 법선은 `parallelFor` 가 건넨 제 구간 조각으로만, 읽기 전용 채널은 일을 만들 때 받은 const 포인터로만
             *          만진다. `vector` 의 비const 인덱싱은 Debug 레이스 검출기가 쓰기로 세어 두 워커가 같은 배열을 동시에 만지는 순간 멈춘다(`MeshModifierParallelTest`).
             */
            struct DeformJob
            {
                const MeshModifier*        _pModifier{ nullptr };
                const MeshModifierContext* _pContext{ nullptr };
                const float2*              _pUV{ nullptr };               ///< 없으면 nullptr
                const float4*              _pColor{ nullptr };            ///< 없으면 nullptr
                const float32*             _pWeight{ nullptr };           ///< 없으면 nullptr(모두 1)
                const float3*              _pOriginalPosition{ nullptr }; ///< `needsOriginalPosition` 일 때만
                float32                    _step{ 0.0f };

                /** @brief 정점 [start, end) 를 변형합니다. 조각의 0 번이 정점 @p start 다(법선 조각이 비면 법선 채널이 없다). */
                void operator()( uint32 start, uint32 end, span<float3> inoutListPosition, span<float3> inoutListNormal ) const
                {
                    for ( uint32 index = start; index < end; ++index )
                    {
                        const uint32  local  = index - start;
                        const float32 weight = _pWeight != nullptr ? MathUtil::saturate( _pWeight[index] ) : 1.0f;
                        if ( weight <= 0.0f )
                            continue;
                        MeshModifierPoint point{};
                        point._position    = inoutListPosition[local];
                        point._normal      = inoutListNormal.empty() == false ? inoutListNormal[local] : float3::UnitY;
                        point._uv          = _pUV != nullptr ? _pUV[index] : float2{ 0.0f, 0.0f };
                        point._color       = _pColor != nullptr ? _pColor[index] : float4{ 1.0f, 1.0f, 1.0f, 1.0f };
                        point._vertexIndex = index;
                        if ( _pOriginalPosition != nullptr )
                        {
                            point._originalPosition     = _pOriginalPosition[index];
                            point._bHasOriginalPosition = true;
                        }

                        const float3 moved       = float3::lerpDelta( point._position, _pModifier->deformPoint( point, *_pContext ), weight );
                        inoutListPosition[local] = moved;
                        if ( inoutListNormal.empty() )
                            continue;

                        // 법선에 수직인 접선 둘을 조금 밀어 변형된 접선을 얻고, 그 외적이 새 법선이다(t1 × t2 = n 이 되게 고른다)
                        const float3      normal   = point._normal;
                        const float3      helper   = MathUtil::abs( normal._x ) < 0.9f ? float3::UnitX : float3::UnitY;
                        const float3      tangent1 = ( normal.cross( helper ) ).normalizeOr( float3::UnitZ, MathUtil::kEpsilon );
                        const float3      tangent2 = normal.cross( tangent1 );
                        MeshModifierPoint shifted  = point;
                        shifted._position          = point._position + tangent1 * _step;
                        const float3 edge1         = float3::lerpDelta( shifted._position, _pModifier->deformPoint( shifted, *_pContext ), weight ) - moved;
                        shifted._position          = point._position + tangent2 * _step;
                        const float3 edge2         = float3::lerpDelta( shifted._position, _pModifier->deformPoint( shifted, *_pContext ), weight ) - moved;
                        inoutListNormal[local]     = ( edge1.cross( edge2 ) ).normalizeOr( normal, MathUtil::kEpsilon );
                    }
                }
            };

            static void transformMesh( TaskSubsystem* pTaskManager, MeshModifierMesh& inoutMesh, const float4x4& pointMatrix, const float4x4& normalMatrix )
            {
                const TransformJob job{ pointMatrix, normalMatrix };
                // 덩어리(`kChunkVertexCount`) 하나보다 작은 메시는 나누지 않는다.
                TaskSubsystem::parallelFor( pTaskManager, static_cast<uint32>( inoutMesh.getVertexCount() ), ParallelSchedule::serialBelow( MeshModifier::kChunkVertexCount ), job, span<float3>( inoutMesh._listPosition ),
                                            inoutMesh.hasNormal() ? span<float3>( inoutMesh._listNormal ) : span<float3>{} );
            }

            static bool isScalarKind( MeshModifierParamKind kind )
            {
                return kind == MeshModifierParamKind::Float || kind == MeshModifierParamKind::Int || kind == MeshModifierParamKind::Bool ||
                       kind == MeshModifierParamKind::Axis;
            }

            /** @brief 선형 키 하나입니다(자동 접선 없음 - 보간이 Linear 면 접선은 안 쓰인다). */
            static FloatCurveKey makeLinearKey( float32 time, float32 value )
            {
                FloatCurveKey key{};
                key._time          = time;
                key._value         = value;
                key._interpolation = CurveInterpolation::Linear;
                key._bAutoTangent  = false;
                return key;
            }

            /**
             * @brief 곡선을 매개변수 규칙으로 다듬어 @p outCurve 에 넣습니다: 유한하지 않은 키는 버리고, 시간은 [0,1] 로 자르고, 접선이 유한하지 않으면 0 으로 하고,
             *        시간 순으로 정렬한 뒤 자동 접선 키의 접선을 다시 센다.
             */
            static void sanitizeCurve( const FloatCurve& source, FloatCurve& outCurve )
            {
                FloatCurve result{};
                result._listKey.reserve( source._listKey.size() );
                for ( const FloatCurveKey& sourceKey : source._listKey )
                {
                    if ( MathUtil::isFinite( sourceKey._time ) == false || MathUtil::isFinite( sourceKey._value ) == false )
                        continue;
                    FloatCurveKey key = sourceKey;
                    key._time         = MathUtil::saturate( key._time );
                    if ( MathUtil::isFinite( key._arriveTangent ) == false )
                        key._arriveTangent = 0.0f;
                    if ( MathUtil::isFinite( key._leaveTangent ) == false )
                        key._leaveTangent = 0.0f;
                    result._listKey.push_back( key );
                }
                result.sortAndComputeAutoTangents();
                outCurve = std::move( result );
            }

            static void makeDefaultValue( const MeshModifierParamDef& def, MeshModifierParamValue& outValue )
            {
                outValue._value = def._default;
                outValue._curve._listKey.clear();
                outValue._listCurve.clear();
                outValue._listNumber.clear();
                outValue._text.clear();
                outValue._listText.clear();
                if ( def._kind == MeshModifierParamKind::Curve )
                {
                    outValue._curve._listKey.push_back( makeLinearKey( 0.0f, def._default._x ) );
                    outValue._curve._listKey.push_back( makeLinearKey( 1.0f, def._default._y ) );
                }
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    MeshModifierBounds MeshModifierBounds::makeFromPoints( const vector<float3>& listPoint )
    {
        MeshModifierBounds bounds{};
        if ( listPoint.empty() )
            return bounds;
        bounds._min = listPoint[0];
        bounds._max = listPoint[0];
        for ( const float3& point : listPoint )
        {
            bounds._min = float3{ MathUtil::min( bounds._min._x, point._x ), MathUtil::min( bounds._min._y, point._y ), MathUtil::min( bounds._min._z, point._z ) };
            bounds._max = float3{ MathUtil::max( bounds._max._x, point._x ), MathUtil::max( bounds._max._y, point._y ), MathUtil::max( bounds._max._z, point._z ) };
        }
        return bounds;
    }
} // namespace sw::editor

namespace sw::editor
{
    float3 MeshModifierGizmo::toModifierSpace( const float3& point ) const
    {
        return toModifierDirection( point - _center );
    }

    float3 MeshModifierGizmo::toBaseSpace( const float3& modifierPoint ) const
    {
        return toBaseDirection( modifierPoint ) + _center;
    }

    float3 MeshModifierGizmo::toModifierDirection( const float3& direction ) const
    {
        // 기준 = Rz · Ry · Rx · 모디파이어 이므로 거꾸로 푼다
        float3 value = MeshModifierInternal::rotateZ( direction, -MathUtil::toRadian( _rotationDegree._z ) );
        value        = MeshModifierInternal::rotateY( value, -MathUtil::toRadian( _rotationDegree._y ) );
        return MeshModifierInternal::rotateX( value, -MathUtil::toRadian( _rotationDegree._x ) );
    }

    float3 MeshModifierGizmo::toBaseDirection( const float3& modifierDirection ) const
    {
        float3 value = MeshModifierInternal::rotateX( modifierDirection, MathUtil::toRadian( _rotationDegree._x ) );
        value        = MeshModifierInternal::rotateY( value, MathUtil::toRadian( _rotationDegree._y ) );
        return MeshModifierInternal::rotateZ( value, MathUtil::toRadian( _rotationDegree._z ) );
    }
} // namespace sw::editor

namespace sw::editor
{
    MeshModifier::MeshModifier()
        : _listParamDef{}
        , _listParamValue{}
        , _typeID{}
        , _name{}
        , _spaceReference{}
        , _gizmo{}
        , _instanceID{ IdentityToken::make() }
        , _bEnabled{ SW_TRUE }
        , _bWorldSpace{ SW_FALSE }
    {
    }

    void MeshModifier::apply( MeshModifierMesh& inoutMesh, const MeshModifierEvaluation& evaluation ) const
    {
        if ( _bEnabled == false || inoutMesh._listPosition.empty() )
            return;

        // 공간은 여기 한 곳에서만 다룬다 — 모디파이어 공간으로 옮겨 걸고 되돌린다. 파생은 공간을 모른다
        const float4x4 localToModifier       = computeLocalToModifier( evaluation );
        const float4x4 modifierToLocal       = localToModifier.inverse();
        const float4x4 localToModifierNormal = modifierToLocal.transpose(); // 법선은 역전치로 옮긴다
        const float4x4 modifierToLocalNormal = localToModifier.transpose();

        MeshModifierContext context{};
        context._pEvaluation     = &evaluation;
        context._axisIndex       = MathUtil::min( _gizmo._axisIndex, 2u );
        context._vertexCount     = static_cast<uint32>( inoutMesh.getVertexCount() );
        context._modifierToWorld = modifierToLocal * evaluation._meshToWorld;
        context._worldToModifier = context._modifierToWorld.inverse();

        // 변형 전 원본 위치도 같은 공간 변환으로 모디파이어 공간에 둔다(스택 입력이 없으면 이 모디파이어의 입력 위치)
        vector<float3> listOriginalPosition;
        if ( needsOriginalPosition() )
        {
            const vector<float3>* pListSource = evaluation._pListStackInputPosition;
            if ( pListSource == nullptr || pListSource->size() != inoutMesh._listPosition.size() )
                pListSource = &inoutMesh._listPosition;
            listOriginalPosition.reserve( pListSource->size() );
            for ( const float3& position : *pListSource )
            {
                listOriginalPosition.push_back( float3::transform( position, localToModifier ) );
            }
            context._pListOriginalPosition = &listOriginalPosition;
        }

        MeshModifierInternal::transformMesh( evaluation._pTaskManager, inoutMesh, localToModifier, localToModifierNormal );
        context._bounds = MeshModifierBounds::makeFromPoints( inoutMesh._listPosition );
        if ( evaluation._pListInputBounds != nullptr )
            evaluation._pListInputBounds->push_back( context._bounds );
        if ( evaluation._pListInputWeight != nullptr )
            evaluation._pListInputWeight->push_back( inoutMesh.hasWeight() ? inoutMesh._listWeight : vector<float32>{} );
        applyToMesh( inoutMesh, context );
        MeshModifierInternal::transformMesh( evaluation._pTaskManager, inoutMesh, modifierToLocal, modifierToLocalNormal );
    }

    float3 MeshModifier::deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const
    {
        (void)context;
        return point._position;
    }

    void MeshModifier::applyToMesh( MeshModifierMesh& inoutMesh, const MeshModifierContext& context ) const
    {
        MeshModifierInternal::DeformJob job{};
        job._pModifier         = this;
        job._pContext          = &context;
        job._pUV               = inoutMesh.hasUV() ? inoutMesh._listUV.data() : nullptr;
        job._pColor            = inoutMesh.hasColor() ? inoutMesh._listColor.data() : nullptr;
        job._pWeight           = inoutMesh.hasWeight() ? inoutMesh._listWeight.data() : nullptr;
        job._pOriginalPosition = context._pListOriginalPosition != nullptr ? context._pListOriginalPosition->data() : nullptr;
        job._step              = MeshModifier::computeJacobianStep( context._bounds );
        // 덩어리(`kChunkVertexCount`) 하나보다 작은 메시는 나누지 않는다. 위치 · 법선은 출력 조각으로, 나머지 채널은 읽기 전용 포인터로 건넨다.
        TaskSubsystem::parallelFor( context.getTaskManager(), static_cast<uint32>( inoutMesh.getVertexCount() ), ParallelSchedule::serialBelow( MeshModifier::kChunkVertexCount ), job,
                                    span<float3>( inoutMesh._listPosition ), inoutMesh.hasNormal() ? span<float3>( inoutMesh._listNormal ) : span<float3>{} );
    }

    void MeshModifier::fitToBounds( const MeshModifierBounds& localBounds )
    {
        if ( localBounds.isValid() == false )
            return;
        _gizmo._center = localBounds.getCenter();
        vector<float3> listCorner;
        listCorner.reserve( 8 );
        for ( uint32 corner = 0; corner < 8; ++corner )
        {
            const float3 local{ ( corner & 1u ) != 0 ? localBounds._max._x : localBounds._min._x, ( corner & 2u ) != 0 ? localBounds._max._y : localBounds._min._y,
                                ( corner & 4u ) != 0 ? localBounds._max._z : localBounds._min._z };
            listCorner.push_back( _gizmo.toModifierSpace( local ) );
        }
        onFitToBounds( MeshModifierBounds::makeFromPoints( listCorner ) );
    }

    void MeshModifier::resetParams()
    {
        for ( size_t index = 0; index < _listParamDef.size(); ++index )
        {
            MeshModifierInternal::makeDefaultValue( _listParamDef[index], _listParamValue[index] );
        }
        onParamsChanged();
    }

    expected<void> MeshModifier::writeExtraJSON( const JSONValue& object ) const
    {
        (void)object;
        return {};
    }

    bool MeshModifier::readExtraJSON( const JSONValue& object )
    {
        (void)object;
        return true;
    }

    void MeshModifier::onParamsChanged()
    {
    }

    bool MeshModifier::packGPUParams( vector<float4>& outListValue ) const
    {
        if ( supportsGPU() == false )
            return false;
        for ( size_t index = 0; index < _listParamDef.size(); ++index )
        {
            const MeshModifierParamKind kind  = _listParamDef[index]._kind;
            const float3&               value = _listParamValue[index]._value;
            if ( MeshModifierInternal::isScalarKind( kind ) )
            {
                outListValue.push_back( float4{ value._x, 0.0f, 0.0f, 0.0f } );
            }
            else if ( kind == MeshModifierParamKind::Vector3 )
            {
                outListValue.push_back( float4{ value._x, value._y, value._z, 0.0f } );
            }
            else if ( kind == MeshModifierParamKind::Curve )
            {
                float32 arrSample[kGPUCurveSampleCount];
                for ( uint32 sample = 0; sample < kGPUCurveSampleCount; ++sample )
                {
                    arrSample[sample] = evaluateCurve( static_cast<uint32>( index ), static_cast<float32>( sample ) / static_cast<float32>( kGPUCurveSampleCount - 1 ) );
                }
                for ( uint32 sample = 0; sample < kGPUCurveSampleCount; sample += 4 )
                {
                    outListValue.push_back( float4{ arrSample[sample], arrSample[sample + 1], arrSample[sample + 2], arrSample[sample + 3] } );
                }
            }
        }
        // 수 목록은 고정 매개변수 뒤에 모은다 - 길이가 가변이라 앞에 두면 뒤따르는 매개변수의 번호가 밀린다(셰이더는 번호를 컴파일 때 안다).
        // 모양: float4(항목 수, 항목 원소 수) 뒤에 원소를 float4 하나에 넷씩 평탄하게(셰이더 `ModifierContext::listValue`). 항목 수는 `_stride` 로 나눈 몫(남는 원소는 CPU 와 같이 버린다).
        for ( size_t index = 0; index < _listParamDef.size(); ++index )
        {
            if ( _listParamDef[index]._kind != MeshModifierParamKind::NumberList )
                continue;
            const vector<float32>& listNumber   = _listParamValue[index]._listNumber;
            const uint32           stride       = _listParamDef[index]._stride > 0 ? _listParamDef[index]._stride : 1u;
            const size_t           itemCount    = listNumber.size() / stride;
            const size_t           elementCount = itemCount * stride;
            outListValue.push_back( float4{ static_cast<float32>( itemCount ), static_cast<float32>( stride ), 0.0f, 0.0f } );
            for ( size_t element = 0; element < elementCount; element += 4 )
            {
                float32 arrValue[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                for ( size_t lane = 0; lane < 4 && element + lane < elementCount; ++lane )
                {
                    arrValue[lane] = listNumber[element + lane];
                }
                outListValue.push_back( float4{ arrValue[0], arrValue[1], arrValue[2], arrValue[3] } );
            }
        }
        return true;
    }

    bool MeshModifier::packGPUInputs( const MeshModifierContext& context, vector<float4>& outListValue ) const
    {
        (void)context;
        (void)outListValue;
        return true;
    }

    void MeshModifier::onFitToBounds( const MeshModifierBounds& modifierBounds )
    {
        (void)modifierBounds;
    }

    float4x4 MeshModifier::computeLocalToModifier( const MeshModifierEvaluation& evaluation ) const
    {
        // 기준 공간 → 모디파이어 공간은 기즈모 행렬(기준 = 모디파이어 · G)의 역이다
        const float4x4 gizmoMatrix = MeshModifierInternal::makeMatrixFromBasis( _gizmo.toBaseDirection( float3::UnitX ), _gizmo.toBaseDirection( float3::UnitY ),
                                                                                _gizmo.toBaseDirection( float3::UnitZ ), _gizmo._center );
        float4x4       result      = gizmoMatrix.inverse();
        if ( _bWorldSpace == false )
            return result;

        float4x4   localToBase = evaluation._meshToWorld;
        float4x4   referenceWorld{};
        const bool bHasReference = _spaceReference.empty() == false && evaluation._pInputs != nullptr &&
                                   evaluation._pInputs->tryGetWorldMatrix( _spaceReference, referenceWorld );
        if ( bHasReference )
            localToBase = localToBase * referenceWorld.inverse();
        result = localToBase * result;
        return result;
    }

    bool MeshModifier::tryGetParamIndex( string_view name, uint32& outIndex ) const
    {
        for ( size_t index = 0; index < _listParamDef.size(); ++index )
        {
            if ( name == string_view( _listParamDef[index]._pName ) )
            {
                outIndex = static_cast<uint32>( index );
                return true;
            }
        }
        return false;
    }

    int32 MeshModifier::getInt( uint32 paramIndex ) const
    {
        return MathUtil::roundToIntClamped<int32>( MathUtil::floor( _listParamValue[paramIndex]._value._x + 0.5f ) );
    }

    uint32 MeshModifier::getAxisIndex( uint32 paramIndex ) const
    {
        const int32 value = getInt( paramIndex );
        return static_cast<uint32>( MathUtil::clamp( value, 0, 2 ) );
    }

    float32 MeshModifier::evaluateCurve( uint32 paramIndex, float32 x ) const
    {
        // 키가 없는 모양 커브는 모양을 주지 않는다(높이 · 무게 0) — 빈 커브의 뜻은 이 수정자가 정한다.
        const auto value = _listParamValue[paramIndex]._curve.evaluate( x );
        return value.has_value() ? *value : 0.0f;
    }

    void MeshModifier::setScalar( uint32 paramIndex, float32 value )
    {
        const MeshModifierParamDef& def = _listParamDef[paramIndex];
        if ( MeshModifierInternal::isScalarKind( def._kind ) == false || MathUtil::isFinite( value ) == false )
            return;
        float32 clamped = value;
        if ( def._kind == MeshModifierParamKind::Bool )
            clamped = value != 0.0f ? 1.0f : 0.0f;
        else if ( def._kind == MeshModifierParamKind::Axis )
            clamped = MathUtil::clamp( MathUtil::floor( value + 0.5f ), 0.0f, 2.0f );
        else if ( def._kind == MeshModifierParamKind::Int )
            clamped = MathUtil::clamp( MathUtil::floor( value + 0.5f ), def._range._min, def._range._max );
        else
            clamped = MathUtil::clamp( value, def._range._min, def._range._max );
        _listParamValue[paramIndex]._value._x = clamped;
    }

    void MeshModifier::setVector3( uint32 paramIndex, const float3& value )
    {
        const MeshModifierParamDef& def = _listParamDef[paramIndex];
        if ( def._kind != MeshModifierParamKind::Vector3 )
            return;
        const bool bFinite = value.isFinite();
        if ( bFinite == false )
            return;
        _listParamValue[paramIndex]._value = float3{ MathUtil::clamp( value._x, def._range._min, def._range._max ), MathUtil::clamp( value._y, def._range._min, def._range._max ),
                                                     MathUtil::clamp( value._z, def._range._min, def._range._max ) };
    }

    void MeshModifier::setCurveKeys( uint32 paramIndex, const vector<float2>& listKey )
    {
        if ( _listParamDef[paramIndex]._kind != MeshModifierParamKind::Curve )
            return;
        FloatCurve curve{};
        curve._listKey.reserve( listKey.size() );
        for ( const float2& key : listKey )
        {
            curve._listKey.push_back( MeshModifierInternal::makeLinearKey( key._x, key._y ) );
        }
        MeshModifierInternal::sanitizeCurve( curve, _listParamValue[paramIndex]._curve );
    }

    void MeshModifier::setNumberList( uint32 paramIndex, const vector<float32>& listNumber )
    {
        const MeshModifierParamDef& def = _listParamDef[paramIndex];
        if ( def._kind != MeshModifierParamKind::NumberList )
            return;
        const size_t     stride        = MathUtil::max<size_t>( def._stride, 1 );
        const size_t     count         = ( listNumber.size() / stride ) * stride;
        vector<float32>& outListNumber = _listParamValue[paramIndex]._listNumber;
        outListNumber.clear();
        outListNumber.reserve( count );
        for ( size_t index = 0; index < count; ++index )
        {
            const float32 value = listNumber[index];
            outListNumber.push_back( MathUtil::isFinite( value ) ? MathUtil::clamp( value, def._range._min, def._range._max ) : 0.0f );
        }
    }

    void MeshModifier::setText( uint32 paramIndex, string_view text )
    {
        const MeshModifierParamKind kind = _listParamDef[paramIndex]._kind;
        if ( kind != MeshModifierParamKind::Reference && kind != MeshModifierParamKind::AssetPath )
            return;
        _listParamValue[paramIndex]._text = string( text );
    }

    void MeshModifier::setParamValue( uint32 paramIndex, const MeshModifierParamValue& value )
    {
        const MeshModifierParamDef& def = _listParamDef[paramIndex];
        switch ( def._kind )
        {
            case MeshModifierParamKind::Float:
            case MeshModifierParamKind::Int:
            case MeshModifierParamKind::Bool:
            case MeshModifierParamKind::Axis:
            {
                setScalar( paramIndex, value._value._x );
                break;
            }
            case MeshModifierParamKind::Vector3:
            {
                setVector3( paramIndex, value._value );
                break;
            }
            case MeshModifierParamKind::Curve:
            {
                MeshModifierInternal::sanitizeCurve( value._curve, _listParamValue[paramIndex]._curve );
                break;
            }
            case MeshModifierParamKind::CurveList:
            {
                const size_t        count      = MathUtil::min( value._listCurve.size(), def.getListLimit() );
                vector<FloatCurve>& listTarget = _listParamValue[paramIndex]._listCurve;
                listTarget.clear();
                listTarget.resize( count );
                for ( size_t index = 0; index < count; ++index )
                {
                    MeshModifierInternal::sanitizeCurve( value._listCurve[index], listTarget[index] );
                }
                break;
            }
            case MeshModifierParamKind::NumberList:
            {
                setNumberList( paramIndex, value._listNumber );
                break;
            }
            case MeshModifierParamKind::Reference:
            case MeshModifierParamKind::AssetPath:
            {
                setText( paramIndex, value._text );
                break;
            }
            case MeshModifierParamKind::ReferenceList:
            {
                const size_t    count      = MathUtil::min( value._listText.size(), def.getListLimit() );
                vector<string>& listTarget = _listParamValue[paramIndex]._listText;
                listTarget.clear();
                for ( size_t index = 0; index < count; ++index )
                {
                    listTarget.push_back( value._listText[index] );
                }
                break;
            }
        }
    }

    uint32 MeshModifier::addParam( const MeshModifierParamDef& def )
    {
        if ( def.hasAcceptedRangeKind() == false )
            reportFatalError( "모디파이어 매개변수 '%#' 의 범위 종류를 그 값 종류로는 그릴 수 없다", def._pName );
        _listParamDef.push_back( def );
        MeshModifierParamValue value{};
        MeshModifierInternal::makeDefaultValue( def, value );
        _listParamValue.push_back( std::move( value ) );
        return static_cast<uint32>( _listParamDef.size() - 1 );
    }
} // namespace sw::editor

namespace sw::editor
{
    uint32 MeshModifier::computeChunkCount( size_t vertexCount )
    {
        return static_cast<uint32>( ( vertexCount + kChunkVertexCount - 1 ) / kChunkVertexCount );
    }

    void MeshModifier::runBlocks( TaskSubsystem* pTaskManager, uint32 count, uint32 serialThreshold, const ParallelBlockDelegate& body )
    {
        TaskSubsystem::parallelFor( pTaskManager, count, ParallelSchedule::serialBelow( serialThreshold ), body );
    }

    float32 MeshModifier::computeJacobianStep( const MeshModifierBounds& bounds )
    {
        return MathUtil::max( bounds.getSize().getLength() * kJacobianStepRatio, kMinJacobianStep );
    }

    bool MeshModifier::packGPUTextureGrid( const MeshModifierContext& context, const string& assetPath, int32 channel, vector<float4>& outListValue )
    {
        const IMeshModifierInputs* pInputs = context.getInputs();
        const size_t               start   = outListValue.size();
        outListValue.push_back( float4{ 0.0f, 0.0f, 0.0f, 0.0f } );
        if ( pInputs == nullptr || assetPath.empty() )
            return false;
        constexpr uint32 kTexelCount = MeshModifier::kGPUTextureResolution * MeshModifier::kGPUTextureResolution;
        vector<float32>  listHeight;
        listHeight.reserve( kTexelCount );
        for ( uint32 row = 0; row < MeshModifier::kGPUTextureResolution; ++row )
        {
            for ( uint32 column = 0; column < MeshModifier::kGPUTextureResolution; ++column )
            {
                const float2 uv{ ( static_cast<float32>( column ) + 0.5f ) / static_cast<float32>( MeshModifier::kGPUTextureResolution ),
                                 ( static_cast<float32>( row ) + 0.5f ) / static_cast<float32>( MeshModifier::kGPUTextureResolution ) };
                float4       color{ 0.0f, 0.0f, 0.0f, 0.0f };
                if ( pInputs->trySampleTexture( assetPath, uv, color ) == false )
                {
                    outListValue.resize( start + 1 ); // 첫 표본 실패 = 에셋을 못 읽었다 - 헤더만 남긴다
                    return false;
                }
                listHeight.push_back( pickTextureChannel( color, channel ) );
            }
        }
        outListValue[start]._x = 1.0f;
        for ( uint32 texel = 0; texel < kTexelCount; texel += 4 )
        {
            outListValue.push_back( float4{ listHeight[texel], listHeight[texel + 1], listHeight[texel + 2], listHeight[texel + 3] } );
        }
        return true;
    }

    float32 MeshModifier::pickTextureChannel( const float4& color, int32 channel )
    {
        switch ( channel )
        {
            case 0:
                return color._x;
            case 1:
                return color._y;
            case 2:
                return color._z;
            case 3:
                return color._w;
            default:
                return Color::computeLuminance( color._x, color._y, color._z );
        }
    }

    float32 MeshModifier::getComponent( const float3& value, uint32 axisIndex )
    {
        if ( axisIndex == 0 )
            return value._x;
        if ( axisIndex == 1 )
            return value._y;
        return value._z;
    }

    void MeshModifier::setComponent( float3& inoutValue, uint32 axisIndex, float32 component )
    {
        if ( axisIndex == 0 )
            inoutValue._x = component;
        else if ( axisIndex == 1 )
            inoutValue._y = component;
        else
            inoutValue._z = component;
    }

    float32 MeshModifier::getAxisLength( const MeshModifierContext& context )
    {
        return shadermath::MeshModifierMath::computeAxisLength( getComponent( context._bounds.getSize(), context._axisIndex ) );
    }

    float32 MeshModifier::getAxisFraction( const float3& point, const MeshModifierContext& context )
    {
        return shadermath::MeshModifierMath::computeAxisFraction( getComponent( point, context._axisIndex ), getAxisLowerBound( context ), getAxisLength( context ) );
    }

    float32 MeshModifier::getAxisLowerBound( const MeshModifierContext& context )
    {
        return getComponent( context._bounds._min, context._axisIndex );
    }

    shadermath::ModifierAxisPoint MeshModifier::toAxisPoint( const float3& value, uint32 axisIndex )
    {
        return shadermath::MeshModifierMath::makeAxisPoint( getComponent( value, axisIndex ), getComponent( value, ( axisIndex + 1 ) % 3 ), getComponent( value, ( axisIndex + 2 ) % 3 ) );
    }

    float3 MeshModifier::fromAxisPoint( const shadermath::ModifierAxisPoint& point, uint32 axisIndex )
    {
        float3 result{ 0.0f, 0.0f, 0.0f };
        setComponent( result, axisIndex, point._height );
        setComponent( result, ( axisIndex + 1 ) % 3, point._u );
        setComponent( result, ( axisIndex + 2 ) % 3, point._v );
        return result;
    }

    void MeshModifier::computeFaceNormals( const vector<float3>& listPosition, vector<float3>& inoutListNormal )
    {
        if ( inoutListNormal.size() != listPosition.size() )
            inoutListNormal.assign( listPosition.size(), float3::UnitY );
        const size_t triangleCount = listPosition.size() / 3;
        for ( size_t triangle = 0; triangle < triangleCount; ++triangle )
        {
            const size_t  first  = triangle * 3;
            const float3  edge1  = listPosition[first + 1] - listPosition[first];
            const float3  edge2  = listPosition[first + 2] - listPosition[first];
            const float3  cross  = edge1.cross( edge2 );
            const float32 length = cross.getLength();
            if ( length <= MathUtil::kEpsilon )
                continue;
            const float3 normal        = cross / length;
            inoutListNormal[first]     = normal;
            inoutListNormal[first + 1] = normal;
            inoutListNormal[first + 2] = normal;
        }
    }
} // namespace sw::editor
