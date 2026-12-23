/**
 * @file LatticeModifier.cpp
 * @brief Sederberg-Parry 격자 FFD 를 구현하고, 사용자 해상도 · 2x2x2 · 3x3x3 · 4x4x4 넷과, 스프라이트(XY 평면)용 2 차원 격자(`FFD2DModifier`)를 등록합니다.
 * @details 변형 = Σ_i Σ_j Σ_k B(i; s) · B(j; t) · B(k; u) · P_ijk, B 는 베른슈타인 기저(차수 = 해상도 - 1). 해상도를 올릴 때는 축마다
 *          차수 올리기(Q_i = i/(m+1) · P_(i-1) + (1 - i/(m+1)) · P_i)를 반복해 변형을 정확히 보존한다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifiers/LatticeModifier.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/ModifierGizmoLogic.h"

#include "mesh/mesh_modifier_math.hlsli" // 격자 상자 좌표 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    namespace
    {
        struct LatticeModifierInternal
        {
            /** @brief 격자 @p countX × @p countY × … 에서 (x, y, z) 제어점의 번호입니다(X 가 가장 빨리 돈다). 축마다 `kMaxResolution` 아래라 int32 에서 넘치지 않는다. */
            static int32 makeIndex( int32 indexX, int32 indexY, int32 indexZ, int32 countX, int32 countY ) { return indexX + countX * ( indexY + countY * indexZ ); }
            /** @brief `makeIndex` 의 반대(번호 → x · y · z)입니다. */
            static void splitIndex( int32 index, int32 countX, int32 countY, int32& outX, int32& outY, int32& outZ )
            {
                outX = index % countX;
                outY = ( index / countX ) % countY;
                outZ = index / ( countX * countY );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    void LatticeModifier::computeBernstein( int32 degree, float32 t, float32* pOutWeight )
    {
        // 드 카스텔조 방식으로 쌓는다(이항 계수를 따로 구하지 않는다)
        pOutWeight[0]           = 1.0f;
        const float32 oneMinusT = 1.0f - t;
        for ( int32 order = 1; order <= degree; ++order )
        {
            float32 carry = 0.0f;
            for ( int32 index = 0; index < order; ++index )
            {
                const float32 value = pOutWeight[index];
                pOutWeight[index]   = carry + oneMinusT * value;
                carry               = t * value;
            }
            pOutWeight[order] = carry;
        }
    }

    LatticeModifier::LatticeModifier( int32 resolution )
        : MeshModifier()
        , _box{ AABB::empty() }
        , _listControlPoint{}
        , _resolutionXParam{ 0 }
        , _resolutionYParam{ 0 }
        , _resolutionZParam{ 0 }
        , _countX{ 0 }
        , _countY{ 0 }
        , _countZ{ 0 }
    {
        const int32   clamped = clampResolution( resolution );
        const float32 value   = static_cast<float32>( clamped );
        _resolutionXParam     = addParam( MeshModifierParamDef{
            "Resolution X", MeshModifierParamKind::Int, kResolutionRange, float3{ value, 0.0f, 0.0f }
        }
                                              .withLayout( "Lattice", "Control points along X" ) );
        _resolutionYParam     = addParam( MeshModifierParamDef{
            "Resolution Y", MeshModifierParamKind::Int, kResolutionRange, float3{ value, 0.0f, 0.0f }
        }
                                              .withLayout( "Lattice", "Control points along Y" ) );
        _resolutionZParam     = addParam( MeshModifierParamDef{
            "Resolution Z", MeshModifierParamKind::Int, kResolutionRange, float3{ value, 0.0f, 0.0f }
        }
                                              .withLayout( "Lattice", "Control points along Z" ) );
        _countX               = clamped;
        _countY               = clamped;
        _countZ               = clamped;
        resetToIdentity();
    }

    LatticeModifier::LatticeModifier()
        : LatticeModifier( kDefaultResolution )
    {
    }

    float3 LatticeModifier::deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const
    {
        const AABB   box  = getEffectiveBox( context._bounds );
        const float3 size = box.getSize();
        using shadermath::MeshModifierMath;
        const float3 normalized{ MeshModifierMath::computeLatticeFraction( point._position._x, box._min._x, size._x, size._x > MathUtil::kEpsilon ),
                                 MeshModifierMath::computeLatticeFraction( point._position._y, box._min._y, size._y, size._y > MathUtil::kEpsilon ),
                                 MeshModifierMath::computeLatticeFraction( point._position._z, box._min._z, size._z, size._z > MathUtil::kEpsilon ) };
        const float3 moved = deformNormalized( normalized );
        return float3{ MeshModifierMath::computeLatticeCoordinate( moved._x, box._min._x, size._x, point._position._x ),
                       MeshModifierMath::computeLatticeCoordinate( moved._y, box._min._y, size._y, point._position._y ),
                       MeshModifierMath::computeLatticeCoordinate( moved._z, box._min._z, size._z, point._position._z ) };
    }

    bool LatticeModifier::packGPUInputs( const MeshModifierContext& context, vector<float4>& outListValue ) const
    {
        // CPU 와 같은 쓰는 상자(저장된 상자, 무효면 입력 정점 상자)를 싣는다 - 셰이더는 고르지 않는다
        const AABB box = getEffectiveBox( context._bounds );
        outListValue.push_back( float4{ static_cast<float32>( _countX ), static_cast<float32>( _countY ), static_cast<float32>( _countZ ), 1.0f } );
        outListValue.push_back( float4{ box._min._x, box._min._y, box._min._z, 0.0f } );
        outListValue.push_back( float4{ box._max._x, box._max._y, box._max._z, 0.0f } );
        for ( const float3& point : _listControlPoint )
        {
            outListValue.push_back( float4{ point._x, point._y, point._z, 0.0f } );
        }
        return true;
    }

    float3 LatticeModifier::deformNormalized( const float3& normalizedPoint ) const
    {
        float32 arrWeightX[kMaxResolution]{};
        float32 arrWeightY[kMaxResolution]{};
        float32 arrWeightZ[kMaxResolution]{};
        computeBernstein( _countX - 1, normalizedPoint._x, arrWeightX );
        computeBernstein( _countY - 1, normalizedPoint._y, arrWeightY );
        computeBernstein( _countZ - 1, normalizedPoint._z, arrWeightZ );

        float3 result{ 0.0f, 0.0f, 0.0f };
        for ( int32 indexZ = 0; indexZ < _countZ; ++indexZ )
        {
            for ( int32 indexY = 0; indexY < _countY; ++indexY )
            {
                const float32 weightYZ = arrWeightY[indexY] * arrWeightZ[indexZ];
                for ( int32 indexX = 0; indexX < _countX; ++indexX )
                {
                    result += getControlPoint( getControlPointIndex( indexX, indexY, indexZ ) ) * ( arrWeightX[indexX] * weightYZ );
                }
            }
        }
        return result;
    }

    expected<void> LatticeModifier::writeExtraJSON( const JSONValue& object ) const
    {
        const JSONValue box = object.set( "box" );
        box.setObject();
        box.set( "valid" ).setBool( _box.isValid() );
        const JSONValue boxMin = box.set( "min" );
        boxMin.setArray();
        boxMin.appendFloat3( _box._min );
        const JSONValue boxMax = box.set( "max" );
        boxMax.setArray();
        boxMax.appendFloat3( _box._max );

        const JSONValue resolution = object.set( "resolution" );
        resolution.setArray();
        resolution.pushBack().setInt( _countX );
        resolution.pushBack().setInt( _countY );
        resolution.pushBack().setInt( _countZ );
        const JSONValue points = object.set( "controlPoints" );
        points.setArray();
        for ( const float3& point : _listControlPoint )
        {
            points.appendFloat3( point );
        }
        return {};
    }

    bool LatticeModifier::readExtraJSON( const JSONValue& object )
    {
        const JSONValue box = object.get( "box" );
        _box                = AABB::empty();
        bool bBoxValid      = false;
        if ( box.isObject() && box.readMember( "valid", Requirement::Optional, bBoxValid ) == false )
            return false;
        if ( bBoxValid )
        {
            const JSONValue boxMin    = box.get( "min" );
            const JSONValue boxMax    = box.get( "max" );
            const bool      bValidBox = boxMin.isArray() && boxMin.size() == 3 && boxMax.isArray() && boxMax.size() == 3 && boxMin.readFloat3( 0, _box._min ) &&
                                        boxMax.readFloat3( 0, _box._max );
            if ( bValidBox == false )
            {
                _box = AABB::empty();
                return false;
            }
        }

        const JSONValue resolution          = object.get( "resolution" );
        const JSONValue points              = object.get( "controlPoints" );
        const bool      bInvalidLatticeData = resolution.isArray() == false || resolution.size() != 3 || points.isArray() == false;
        if ( bInvalidLatticeData )
            return false;
        const optional<int32> countX     = resolution.at( 0 ).read<int32>();
        const optional<int32> countY     = resolution.at( 1 ).read<int32>();
        const optional<int32> countZ     = resolution.at( 2 ).read<int32>();
        const bool            bCountRead = countX.has_value() && countY.has_value() && countZ.has_value();
        const bool            bValidSize = bCountRead && kMinResolution <= *countX && *countX <= kMaxResolution && kMinResolution <= *countY && *countY <= kMaxResolution &&
                                           kMinResolution <= *countZ && *countZ <= kMaxResolution;
        if ( bValidSize == false || points.size() != MathUtil::multiplySize( *countX, *countY, *countZ, 3 ) )
        {
            resetToIdentity();
            return false;
        }
        _countX = *countX;
        _countY = *countY;
        _countZ = *countZ;
        _listControlPoint.assign( MathUtil::multiplySize( _countX, _countY, _countZ ), float3{ 0.0f, 0.0f, 0.0f } );
        for ( size_t index = 0; index < _listControlPoint.size(); ++index )
        {
            if ( points.readFloat3( index * 3, _listControlPoint[index] ) == false )
            {
                resetToIdentity();
                return false;
            }
        }
        syncResolutionParams();
        return true;
    }

    void LatticeModifier::onParamsChanged()
    {
        setResolution( getInt( _resolutionXParam ), getInt( _resolutionYParam ), getInt( _resolutionZParam ) );
    }

    void LatticeModifier::setResolution( int32 countX, int32 countY, int32 countZ )
    {
        const int32 newX                 = clampResolution( countX );
        const int32 newY                 = clampResolution( countY );
        const int32 newZ                 = clampResolution( countZ );
        const bool  bResolutionUnchanged = newX == _countX && newY == _countY && newZ == _countZ;
        if ( bResolutionUnchanged )
        {
            syncResolutionParams();
            return;
        }

        const bool bOnlyGrows = newX >= _countX && newY >= _countY && newZ >= _countZ;
        if ( bOnlyGrows )
        {
            while ( _countX < newX )
            {
                elevateAxis( 0 );
            }
            while ( _countY < newY )
            {
                elevateAxis( 1 );
            }
            while ( _countZ < newZ )
            {
                elevateAxis( 2 );
            }
        }
        else
        {
            // 차수를 내리면 같은 다항식을 정확히 담을 수 없다 — 옛 변형을 새 항등 격자점에서 표본한다
            vector<float3> listResampled;
            listResampled.reserve( MathUtil::multiplySize( newX, newY, newZ ) );
            for ( int32 indexZ = 0; indexZ < newZ; ++indexZ )
            {
                for ( int32 indexY = 0; indexY < newY; ++indexY )
                {
                    for ( int32 indexX = 0; indexX < newX; ++indexX )
                    {
                        const float3 identity{ static_cast<float32>( indexX ) / static_cast<float32>( newX - 1 ),
                                               static_cast<float32>( indexY ) / static_cast<float32>( newY - 1 ),
                                               static_cast<float32>( indexZ ) / static_cast<float32>( newZ - 1 ) };
                        listResampled.push_back( deformNormalized( identity ) );
                    }
                }
            }
            _listControlPoint = std::move( listResampled );
            _countX           = newX;
            _countY           = newY;
            _countZ           = newZ;
        }
        syncResolutionParams();
    }

    void LatticeModifier::resetToIdentity()
    {
        _listControlPoint.assign( MathUtil::multiplySize( _countX, _countY, _countZ ), float3{ 0.0f, 0.0f, 0.0f } );
        for ( int32 index = 0; index < getControlPointCount(); ++index )
        {
            _listControlPoint[static_cast<size_t>( index )] = getIdentityControlPoint( index );
        }
    }

    void LatticeModifier::moveControlPoint( int32 index, const float3& delta )
    {
        if ( index < 0 || getControlPointCount() <= index )
            return;
        _listControlPoint[static_cast<size_t>( index )] += delta;
    }

    void LatticeModifier::collectControlGrid( const AABB& inputBox, MeshModifierControlGrid& outGrid ) const
    {
        outGrid           = MeshModifierControlGrid{};
        outGrid._box      = getEffectiveBox( inputBox );
        outGrid._countX   = _countX;
        outGrid._countY   = _countY;
        outGrid._countZ   = _countZ;
        const float3 size = outGrid._box.getSize();
        outGrid._listLocal.reserve( _listControlPoint.size() );
        for ( const float3& normalized : _listControlPoint )
        {
            outGrid._listLocal.push_back( float3{ outGrid._box._min._x + normalized._x * size._x, outGrid._box._min._y + normalized._y * size._y,
                                                  outGrid._box._min._z + normalized._z * size._z } );
        }
    }

    void LatticeModifier::dragControlPoint( int32 index, const float3& delta, bool bMirror, uint32 mirrorAxis )
    {
        moveControlPoints( vector<int32>{ index }, delta, bMirror, mirrorAxis );
    }

    void LatticeModifier::moveControlPoints( const vector<int32>& listIndex, const float3& delta, bool bMirror, uint32 mirrorAxisIndex )
    {
        for ( const int32 index : listIndex )
        {
            moveControlPoint( index, delta );
        }
        if ( bMirror == false || mirrorAxisIndex > 2 )
            return;
        float3 mirroredDelta = delta;
        MeshModifier::setComponent( mirroredDelta, mirrorAxisIndex, -MeshModifier::getComponent( delta, mirrorAxisIndex ) );
        for ( const int32 index : listIndex )
        {
            const optional<int32> mirrorIndex = ModifierGizmoLogic::findMirrorIndex( index, _countX, _countY, _countZ, mirrorAxisIndex );
            if ( mirrorIndex.has_value() == false )
                continue;
            const bool bSelected = *mirrorIndex == index || VectorUtil::contains( listIndex, *mirrorIndex );
            if ( bSelected == false )
                moveControlPoint( *mirrorIndex, mirroredDelta );
        }
    }

    int32 LatticeModifier::getControlPointIndex( int32 indexX, int32 indexY, int32 indexZ ) const
    {
        return LatticeModifierInternal::makeIndex( indexX, indexY, indexZ, _countX, _countY );
    }

    void LatticeModifier::setControlPoint( int32 index, const float3& normalizedPosition )
    {
        if ( index < 0 || getControlPointCount() <= index )
            return;
        _listControlPoint[static_cast<size_t>( index )] = normalizedPosition;
    }

    float3 LatticeModifier::getIdentityControlPoint( int32 index ) const
    {
        int32 indexX = 0;
        int32 indexY = 0;
        int32 indexZ = 0;
        LatticeModifierInternal::splitIndex( index, _countX, _countY, indexX, indexY, indexZ );
        return float3{ static_cast<float32>( indexX ) / static_cast<float32>( _countX - 1 ), static_cast<float32>( indexY ) / static_cast<float32>( _countY - 1 ),
                       static_cast<float32>( indexZ ) / static_cast<float32>( _countZ - 1 ) };
    }

    AABB LatticeModifier::getEffectiveBox( const AABB& fallback ) const
    {
        return _box.isValid() ? _box : fallback;
    }

    void LatticeModifier::onFitToBounds( const AABB& modifierBounds )
    {
        _box = modifierBounds;
    }

    void LatticeModifier::elevateAxis( uint32 axisIndex )
    {
        using Internal         = LatticeModifierInternal;
        const int32    oldX    = _countX;
        const int32    oldY    = _countY;
        const int32    oldZ    = _countZ;
        const int32    newX    = axisIndex == 0 ? oldX + 1 : oldX;
        const int32    newY    = axisIndex == 1 ? oldY + 1 : oldY;
        const int32    newZ    = axisIndex == 2 ? oldZ + 1 : oldZ;
        const int32    degree  = ( axisIndex == 0 ? oldX : ( axisIndex == 1 ? oldY : oldZ ) ) - 1; // 옛 차수 m
        const float32  divisor = static_cast<float32>( degree + 1 );
        vector<float3> listElevated( MathUtil::multiplySize( newX, newY, newZ ), float3{ 0.0f, 0.0f, 0.0f } );
        for ( int32 indexZ = 0; indexZ < newZ; ++indexZ )
        {
            for ( int32 indexY = 0; indexY < newY; ++indexY )
            {
                for ( int32 indexX = 0; indexX < newX; ++indexX )
                {
                    const int32   along = axisIndex == 0 ? indexX : ( axisIndex == 1 ? indexY : indexZ );
                    const float32 ratio = static_cast<float32>( along ) / divisor;
                    float3        value{ 0.0f, 0.0f, 0.0f };
                    if ( along > 0 )
                    {
                        const int32 previousX = axisIndex == 0 ? indexX - 1 : indexX;
                        const int32 previousY = axisIndex == 1 ? indexY - 1 : indexY;
                        const int32 previousZ = axisIndex == 2 ? indexZ - 1 : indexZ;
                        value += _listControlPoint[static_cast<size_t>( Internal::makeIndex( previousX, previousY, previousZ, oldX, oldY ) )] * ratio;
                    }
                    if ( along <= degree )
                        value += _listControlPoint[static_cast<size_t>( Internal::makeIndex( indexX, indexY, indexZ, oldX, oldY ) )] * ( 1.0f - ratio );
                    listElevated[static_cast<size_t>( Internal::makeIndex( indexX, indexY, indexZ, newX, newY ) )] = value;
                }
            }
        }
        _listControlPoint = std::move( listElevated );
        _countX           = newX;
        _countY           = newY;
        _countZ           = newZ;
    }

    void LatticeModifier::syncResolutionParams()
    {
        setScalar( _resolutionXParam, static_cast<float32>( _countX ) );
        setScalar( _resolutionYParam, static_cast<float32>( _countY ) );
        setScalar( _resolutionZParam, static_cast<float32>( _countZ ) );
    }
} // namespace sw::editor

namespace sw::editor
{
    namespace
    {
        /** @brief 해상도 @p TResolution 의 격자입니다. FFD 2x2x2(삼선형) · 3x3x3(2차) · 4x4x4(3차)는 시작 해상도만 다른 같은 모디파이어라 파생 형식 없이 등록 id 만 나눈다. */
        template <int32 TResolution>
        unique_ptr<MeshModifier> createLatticePreset()
        {
            return make_unique<LatticeModifier>( TResolution );
        }
    } // namespace

    SW_MESH_MODIFIER( LatticeModifier, "lattice", "Lattice (Custom)", "Lattice", SW_MODIFIER_LATTICE );
    SW_MESH_MODIFIER_PRESET( LatticeFFD2, "ffd2", "FFD 2x2x2", "Lattice", &createLatticePreset<2>, SW_MODIFIER_FFD2 );
    SW_MESH_MODIFIER_PRESET( LatticeFFD3, "ffd3", "FFD 3x3x3", "Lattice", &createLatticePreset<3>, SW_MODIFIER_FFD3 );
    SW_MESH_MODIFIER_PRESET( LatticeFFD4, "ffd4", "FFD 4x4x4", "Lattice", &createLatticePreset<4>, SW_MODIFIER_FFD4 );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 스프라이트 사각형 메시(XY 평면)에 2 차원 격자 자유 형태 변형(베른슈타인 FFD)을 거는 모디파이어입니다. Z 는 그대로 둡니다.
     * @details 스프라이트 메시(`SlicedSpriteDef`)는 XY 평면에 폭 · 높이로 놓인 사각형이라, 3 차원 격자(`LatticeModifier`) 대신 XY 만 보는 단순판을 따로 둔다.
     *          격자 상자 = 입력 정점 상자의 XY. 정규 좌표 (s, t) ∈ [0,1]^2 에서 변형 = (s, t) + Σ_i Σ_j B(i; s) · B(j; t) · D_ij,
     *          D_ij 는 제어점 (i, j) 의 이동량(상자 크기 비율)이다. 베른슈타인 기저는 선형 정밀도가 있어 이동량이 모두 0 이면 정확히 항등이다.
     *          이동량은 `Offsets` 목록에 제어점 순서(i + 해상도X · j)로 dx dy 두 개씩 둔다. 모자란 항목은 0, 넘치는 항목은 버린다 —
     *          해상도를 바꾸면 같은 목록을 새 격자 순서로 다시 읽는다. 상자 폭이나 높이가 0 이면 그 축은 그대로 둔다.
     *          해상도 범위와 베른슈타인 기저는 3 차원 격자의 것을 그대로 쓴다(`LatticeModifier::kMinResolution` · `kMaxResolution` · `computeBernstein`).
     */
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
