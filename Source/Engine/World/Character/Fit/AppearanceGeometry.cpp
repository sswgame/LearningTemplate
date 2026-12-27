#include "pch.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/PositionWelder.h"

#include "Engine/World/Character/Fit/BodyShapeSet.h"

namespace sw
{
    namespace
    {
        struct AppearanceGeometryInternal
        {
            static constexpr uint32 kNoVertex = constant::invalid_index::kUint32;

            static uint64 makeEdgeKey( uint32 from, uint32 to ) { return ( static_cast<uint64>( from ) << 32 ) | static_cast<uint64>( to ); }

            /**
             * @brief 정점마다, 허용 오차 안의 같은 위치를 가진 첫 정점 번호를 씁니다(용접). UV 이음매로 갈라진 정점이 한 정점으로 보입니다.
             * @details 대표는 정점 번호 순서로 처음 본 정점이라 같은 입력이면 같은 결과다.
             */
            static void makeWeldedVertexMap( const AppearanceGeometry& geometry, vector<uint32>& outWeldedList )
            {
                vector<uint32> pointIndices;
                PositionWelder welder;
                welder.weldAll( span<const float3>{ geometry._positionList.data(), geometry._positionList.size() }, pointIndices );
                // 대표 점 번호는 처음 본 순서로 매겨지므로, 새 번호가 나올 때의 정점이 그 점의 첫 정점이다.
                vector<uint32> firstVertices;
                firstVertices.reserve( welder.getPointCount() );
                outWeldedList.resize( pointIndices.size() );
                for ( uint32 vertex = 0; vertex < pointIndices.size(); ++vertex )
                {
                    const uint32 pointIndex = pointIndices[vertex];
                    if ( pointIndex == firstVertices.size() )
                        firstVertices.push_back( vertex );
                    outWeldedList[vertex] = firstVertices[pointIndex];
                }
            }

            /**
             * @brief 용접 정점(@p outWeldedList) 기준으로 방향 있는 모서리(시작 → 끝)마다 나온 수를 셉니다.
             * @return 길이 0 모서리(한 위치로 접힌 삼각형)가 있으면 true 입니다. 그래도 모든 모서리를 센다.
             */
            [[nodiscard]] static bool countWeldedEdges( const AppearanceGeometry& geometry, vector<uint32>& outWeldedList, unordered_map<uint64, uint32>& outEdgeCountMap )
            {
                makeWeldedVertexMap( geometry, outWeldedList );
                outEdgeCountMap.clear();
                bool bDegenerate = false;
                for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
                {
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        const uint32 from = outWeldedList[geometry.getCornerVertexIndex( triangle, corner )];
                        const uint32 to   = outWeldedList[geometry.getCornerVertexIndex( triangle, ( corner + 1 ) % 3 )];
                        bDegenerate       = bDegenerate || from == to;
                        ++outEdgeCountMap[makeEdgeKey( from, to )];
                    }
                }
                return bDegenerate;
            }

            static uint16 getOrCreateGroup( AppearanceGeometry& inoutTarget, const hashed_string& name )
            {
                const optional<uint16> found = inoutTarget.findGroup( name );
                if ( found.has_value() )
                    return *found;
                inoutTarget._groupNames.push_back( name );
                return static_cast<uint16>( inoutTarget._groupNames.size() - 1 );
            }
        };
    } // namespace

    optional<uint32> SkinInfluence::findDominantJoint() const
    {
        optional<uint32> bestJoint;
        float32          bestWeight = 0.0f;
        for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
        {
            if ( _weights[slot] > bestWeight )
            {
                bestWeight = _weights[slot];
                bestJoint  = static_cast<uint32>( _jointArray[slot] );
            }
        }
        return bestJoint;
    }

    bool AppearanceGeometry::isValid() const
    {
        const size_t vertexCount = _positionList.size();
        if ( _indexList.size() % 3 != 0 )
            return false;
        const bool bNormalMismatch             = _normalList.empty() == false && _normalList.size() != vertexCount;
        const bool bUVMismatch                 = _uvList.empty() == false && _uvList.size() != vertexCount;
        const bool bSkinMismatch               = _skins.empty() == false && _skins.size() != vertexCount;
        const bool bGroupMismatch              = _vertexGroups.empty() == false && _vertexGroups.size() != vertexCount;
        const bool bPartMismatch               = _triangleParts.empty() == false && _triangleParts.size() != getTriangleCount();
        const bool bInconsistentGeometryArrays = bNormalMismatch || bUVMismatch || bSkinMismatch || bGroupMismatch || bPartMismatch;
        if ( bInconsistentGeometryArrays )
            return false;
        return hasValidVertexIndices();
    }

    bool AppearanceGeometry::hasValidVertexIndices() const
    {
        const size_t vertexCount = _positionList.size();
        for ( const uint32 index : _indexList )
        {
            if ( index >= vertexCount )
                return false;
        }
        for ( const GeometryMorphTarget& morph : _morphs )
        {
            if ( morph._positionDeltas.size() != vertexCount )
                return false;
        }
        return true;
    }

    optional<uint16> AppearanceGeometry::findGroup( const hashed_string& name ) const
    {
        return VectorUtil::findIndex<uint16>( _groupNames, name );
    }

    const GeometryMorphTarget* AppearanceGeometry::findMorph( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&GeometryMorphTarget::_name>( _morphs, name );
    }

    void AppearanceGeometry::computeVertexNormals()
    {
        CharacterGeometryUtil::computeVertexNormals( _positionList,
                                                     _indexList, _normalList );
    }

    void AppearanceGeometry::clear()
    {
        _positionList.clear();
        _normalList.clear();
        _uvList.clear();
        _indexList.clear();
        _skins.clear();
        _vertexGroups.clear();
        _groupNames.clear();
        _triangleParts.clear();
        _morphs.clear();
    }

    expected<int32> CharacterBoneArray::addBone( const hashed_string& name, int32 parentIndex, const float4x4& localTransform )
    {
        const int32 boneCount = static_cast<int32>( _nameList.size() );
        if ( parentIndex < constant::invalid_index::kInt32 || parentIndex >= boneCount )
            return unexpected( Error{ ErrorType::InvalidArgument, "the parent is not an already-added bone", name.c_str() } );
        // `findBone` 은 첫 일치다 — 같은 이름의 뒤 본은 소켓 · 맞춤이 찾지 못한다(`Skeleton::addBone` 과 같은 규칙).
        if ( findBone( name ).has_value() )
            return unexpected( Error{ ErrorType::InvalidArgument, "a bone with this name already exists", name.c_str() } );
        _nameList.push_back( name );
        _parents.push_back( parentIndex );
        _localList.push_back( localTransform );
        _models.push_back( parentIndex < 0 ? localTransform : localTransform * _models[static_cast<size_t>( parentIndex )] );
        return boneCount;
    }

    optional<uint32> CharacterBoneArray::findBone( const hashed_string& name ) const
    {
        return VectorUtil::findIndex<uint32>( _nameList, name );
    }

    optional<float4x4> CharacterBoneArray::findModelTransform( const hashed_string& name ) const
    {
        const optional<uint32> boneIndex = findBone( name );
        if ( boneIndex.has_value() == false || *boneIndex >= _models.size() )
            return nullopt;
        return _models[*boneIndex];
    }

    void CharacterBoneArray::computeModelTransforms()
    {
        _models.resize( _localList.size() );
        for ( size_t boneIndex = 0; boneIndex < _localList.size(); ++boneIndex )
        {
            const int32 parentIndex = _parents[boneIndex];
            _models[boneIndex]      = parentIndex < 0 ? _localList[boneIndex] : _localList[boneIndex] * _models[static_cast<size_t>( parentIndex )];
        }
    }

    float3 CharacterGeometryUtil::makeUnitOr( const float3& value, const float3& fallback )
    {
        const float32 lengthSquared = value.getLengthSquared();
        if ( lengthSquared <= MathUtil::kEpsilonSquared )
            return fallback;
        return value * ( 1.0f / MathUtil::sqrt( lengthSquared ) );
    }

    float4x4 CharacterGeometryUtil::blendTransforms( const float4x4& from, const float4x4& to, float32 weight )
    {
        float3     fromScale;
        float3     toScale;
        quaternion fromRotation;
        quaternion toRotation;
        float3     fromTranslation;
        float3     toTranslation;
        (void)from.decomposeLossy( fromScale, fromRotation, fromTranslation );
        (void)to.decomposeLossy( toScale, toRotation, toTranslation );
        return float4x4::makeTrs( float3::lerp( fromTranslation, toTranslation, weight ), quaternion::slerp( fromRotation, toRotation, weight ),
                                  float3::lerp( fromScale, toScale, weight ) );
    }

    float3 CharacterGeometryUtil::findClosestPointOnTriangle( const float3& point, const float3& a, const float3& b, const float3& c, float32& outU, float32& outV )
    {
        // Ericson, Real-Time Collision Detection 5.1.5 를 따른다. 보로노이 영역으로 나눠 가장 가까운 점을 고른다.
        const float3  ab = b - a;
        const float3  ac = c - a;
        const float3  ap = point - a;
        const float32 d1 = ab.dot( ap );
        const float32 d2 = ac.dot( ap );
        if ( d1 <= 0.0f && d2 <= 0.0f )
        {
            outU = 0.0f;
            outV = 0.0f;
            return a;
        }
        const float3  bp = point - b;
        const float32 d3 = ab.dot( bp );
        const float32 d4 = ac.dot( bp );
        if ( d3 >= 0.0f && d4 <= d3 )
        {
            outU = 1.0f;
            outV = 0.0f;
            return b;
        }
        const float32 vc               = d1 * d4 - d3 * d2;
        const bool    bClosestOnEdgeAB = vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f;
        if ( bClosestOnEdgeAB )
        {
            const float32 edgeWeight = d1 / ( d1 - d3 );
            outU                     = edgeWeight;
            outV                     = 0.0f;
            return a + ab * edgeWeight;
        }
        const float3  cp = point - c;
        const float32 d5 = ab.dot( cp );
        const float32 d6 = ac.dot( cp );
        if ( d6 >= 0.0f && d5 <= d6 )
        {
            outU = 0.0f;
            outV = 1.0f;
            return c;
        }
        const float32 vb               = d5 * d2 - d1 * d6;
        const bool    bClosestOnEdgeAC = vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f;
        if ( bClosestOnEdgeAC )
        {
            const float32 edgeWeight = d2 / ( d2 - d6 );
            outU                     = 0.0f;
            outV                     = edgeWeight;
            return a + ac * edgeWeight;
        }
        const float32 va               = d3 * d6 - d5 * d4;
        const bool    bClosestOnEdgeBC = va <= 0.0f && ( d4 - d3 ) >= 0.0f && ( d5 - d6 ) >= 0.0f;
        if ( bClosestOnEdgeBC )
        {
            const float32 edgeWeight = ( d4 - d3 ) / ( ( d4 - d3 ) + ( d5 - d6 ) );
            outU                     = 1.0f - edgeWeight;
            outV                     = edgeWeight;
            return b + ( c - b ) * edgeWeight;
        }
        const float32 denominator = 1.0f / ( va + vb + vc );
        outU                      = vb * denominator;
        outV                      = vc * denominator;
        return a + ab * outU + ac * outV;
    }

    float3 CharacterGeometryUtil::interpolateBarycentric( const float3& a, const float3& b, const float3& c, float32 u, float32 v )
    {
        return a * ( 1.0f - u - v ) + b * u + c * v;
    }

    float32 CharacterGeometryUtil::computeFalloff( float32 normalizedDistance )
    {
        return 1.0f - MathUtil::smoothstep( 0.0f, 1.0f, normalizedDistance );
    }

    void CharacterGeometryUtil::computeVertexNormals( vector_reference<const float3> positions, vector_reference<const uint32> indices, vector<float3>& outNormals )
    {
        outNormals.assign( positions.size(), float3::Zero );
        for ( size_t corner = 0; corner + 2 < indices.size(); corner += 3 )
        {
            const uint32 indexA = indices[corner];
            const uint32 indexB = indices[corner + 1];
            const uint32 indexC = indices[corner + 2];
            // 외적의 길이가 면적의 두 배라 그대로 더하면 면적 가중이다.
            const float3 faceNormal = ( positions[indexB] - positions[indexA] ).cross( positions[indexC] - positions[indexA] );
            outNormals[indexA] += faceNormal;
            outNormals[indexB] += faceNormal;
            outNormals[indexC] += faceNormal;
        }
        for ( float3& normal : outNormals )
        {
            normal = makeUnitOr( normal, float3::UnitY );
        }
    }

    void AppearanceGeometry::applyMorphs( vector_reference<const BodyMorphWeight> morphWeights )
    {
        const uint32 vertexCount     = getVertexCount();
        bool         bNormalsChanged = false;
        for ( const BodyMorphWeight& morphWeight : morphWeights )
        {
            const GeometryMorphTarget* pMorph     = findMorph( morphWeight._morph );
            const bool                 bSkipMorph = pMorph == nullptr || pMorph->_positionDeltas.size() != vertexCount || morphWeight._weight == 0.0f;
            if ( bSkipMorph )
                continue;
            for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
            {
                _positionList[vertex] += pMorph->_positionDeltas[vertex] * morphWeight._weight;
            }
            if ( pMorph->_normalDeltas.size() == vertexCount && _normalList.size() == vertexCount )
            {
                for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
                {
                    _normalList[vertex] += pMorph->_normalDeltas[vertex] * morphWeight._weight;
                }
                bNormalsChanged = true;
            }
        }
        if ( bNormalsChanged == false )
            return;
        for ( float3& normal : _normalList )
        {
            normal = CharacterGeometryUtil::makeUnitOr( normal, float3::UnitY );
        }
    }

    void AppearanceGeometry::skinToPose( const CharacterBoneArray& bindBones, const CharacterBoneArray& poseBones, AppearanceGeometry& outGeometry ) const
    {
        outGeometry = *this;
        if ( isSkinned() == false || bindBones.getBoneCount() != poseBones.getBoneCount() )
            return;
        vector<float4x4> skinMatrices( bindBones.getBoneCount() );
        for ( uint32 boneIndex = 0; boneIndex < bindBones.getBoneCount(); ++boneIndex )
        {
            skinMatrices[boneIndex] = bindBones._models[boneIndex].inverse() * poseBones._models[boneIndex];
        }
        const bool bHasNormal = _normalList.size() == _positionList.size();
        for ( uint32 vertex = 0; vertex < getVertexCount(); ++vertex )
        {
            const SkinInfluence& influence = _skins[vertex];
            float3               position  = float3::Zero;
            float3               normal    = float3::Zero;
            float32              total     = 0.0f;
            for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
            {
                const float32 weight = influence._weights[slot];
                const uint16  joint  = influence._jointArray[slot];
                if ( weight <= 0.0f || joint >= skinMatrices.size() )
                    continue;
                position += float3::transform( _positionList[vertex], skinMatrices[joint] ) * weight;
                if ( bHasNormal )
                    normal += float3::transformVector( _normalList[vertex], skinMatrices[joint] ) * weight;
                total += weight;
            }
            if ( total <= 0.0f )
                continue;
            outGeometry._positionList[vertex] = position * ( 1.0f / total );
            if ( bHasNormal )
                outGeometry._normalList[vertex] = CharacterGeometryUtil::makeUnitOr( normal, _normalList[vertex] );
        }
    }

    void AppearanceGeometry::extractTriangles( const AppearanceGeometry& source, vector_reference<const uint8> triangleSelectedList, AppearanceGeometry& outGeometry,
                                               vector<uint32>* pOutVertexRemaps )
    {
        outGeometry.clear();
        // 아래는 인덱스와 모프 델타를 정점 번호로 바로 읽는다
        if ( SW_ENSURE( source.hasValidVertexIndices(), "AppearanceGeometry::extractTriangles:원본의 인덱스 · 모프 델타가 정점 수와 맞지 않는다" ) == false )
            return;
        outGeometry._groupNames      = source._groupNames;
        const uint32   vertexCount   = source.getVertexCount();
        const uint32   triangleCount = MathUtil::min( source.getTriangleCount(), static_cast<uint32>( triangleSelectedList.size() ) );
        vector<uint32> remaps( vertexCount, AppearanceGeometryInternal::kNoVertex );
        // 남는 정점은 원래 순서를 유지한다. 다시 분리한 부품이 원본과 같은 정점 번호를 갖게 하려는 것이다.
        for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
        {
            if ( triangleSelectedList[triangle] == 0 )
                continue;
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                remaps[source.getCornerVertexIndex( triangle, corner )] = 0;
            }
        }
        vector<uint32> keptVertices;
        for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
        {
            if ( remaps[vertex] == AppearanceGeometryInternal::kNoVertex )
                continue;
            remaps[vertex] = static_cast<uint32>( keptVertices.size() );
            keptVertices.push_back( vertex );
        }
        for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
        {
            if ( triangleSelectedList[triangle] == 0 )
                continue;
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                outGeometry._indexList.push_back( remaps[source.getCornerVertexIndex( triangle, corner )] );
            }
            if ( source._triangleParts.size() == source.getTriangleCount() )
                outGeometry._triangleParts.push_back( source._triangleParts[triangle] );
        }
        const bool bHasNormal = source._normalList.size() == vertexCount;
        const bool bHasUV     = source._uvList.size() == vertexCount;
        const bool bHasSkin   = source._skins.size() == vertexCount;
        const bool bHasGroup  = source._vertexGroups.size() == vertexCount;
        for ( const uint32 vertex : keptVertices )
        {
            outGeometry._positionList.push_back( source._positionList[vertex] );
            if ( bHasNormal )
                outGeometry._normalList.push_back( source._normalList[vertex] );
            if ( bHasUV )
                outGeometry._uvList.push_back( source._uvList[vertex] );
            if ( bHasSkin )
                outGeometry._skins.push_back( source._skins[vertex] );
            if ( bHasGroup )
                outGeometry._vertexGroups.push_back( source._vertexGroups[vertex] );
        }
        for ( const GeometryMorphTarget& morph : source._morphs )
        {
            GeometryMorphTarget extracted;
            extracted._name            = morph._name;
            const bool bHasNormalDelta = morph._normalDeltas.size() == vertexCount;
            for ( const uint32 vertex : keptVertices )
            {
                extracted._positionDeltas.push_back( morph._positionDeltas[vertex] );
                if ( bHasNormalDelta )
                    extracted._normalDeltas.push_back( morph._normalDeltas[vertex] );
            }
            outGeometry._morphs.push_back( std::move( extracted ) );
        }
        if ( pOutVertexRemaps != nullptr )
            *pOutVertexRemaps = std::move( remaps );
    }

    void AppearanceGeometry::splitByTriangleMask( const AppearanceGeometry& source, vector_reference<const uint8> triangleSeveredList, AppearanceGeometry& outKept,
                                                  AppearanceGeometry& outSevered )
    {
        // 마스크가 짧으면 남은 삼각형은 남긴다.
        const uint32  triangleCount = source.getTriangleCount();
        vector<uint8> keptList( triangleCount, SW_TRUE );
        vector<uint8> severedList( triangleCount, SW_FALSE );
        for ( uint32 triangle = 0; triangle < triangleCount && triangle < triangleSeveredList.size(); ++triangle )
        {
            const bool bSevered   = triangleSeveredList[triangle] != 0;
            keptList[triangle]    = bSevered ? SW_FALSE : SW_TRUE;
            severedList[triangle] = bSevered ? SW_TRUE : SW_FALSE;
        }
        extractTriangles( source, keptList, outKept );
        extractTriangles( source, severedList, outSevered );
    }

    void AppearanceGeometry::appendGeometry( AppearanceGeometry& inoutTarget, const AppearanceGeometry& source, uint16 trianglePart )
    {
        if ( SW_ENSURE( source.hasValidVertexIndices(), "AppearanceGeometry::appendGeometry:원본의 인덱스 · 모프 델타가 정점 수와 맞지 않는다" ) == false )
            return;
        const uint32 baseVertex        = inoutTarget.getVertexCount();
        const uint32 sourceVertexCount = source.getVertexCount();
        const uint32 targetTriangles   = inoutTarget.getTriangleCount();
        // 선택 필드는 한쪽에만 있어도 맞춰 채운다(없는 쪽은 기본값).
        const bool bAnyNormal = inoutTarget._normalList.empty() == false || source._normalList.empty() == false;
        const bool bAnyUV     = inoutTarget._uvList.empty() == false || source._uvList.empty() == false;
        const bool bAnySkin   = inoutTarget._skins.empty() == false || source._skins.empty() == false;
        const bool bAnyGroup  = inoutTarget._vertexGroups.empty() == false || source._vertexGroups.empty() == false;
        if ( bAnyNormal )
            inoutTarget._normalList.resize( baseVertex, float3::UnitY );
        if ( bAnyUV )
            inoutTarget._uvList.resize( baseVertex, float2::Zero );
        if ( bAnySkin )
            inoutTarget._skins.resize( baseVertex, SkinInfluence{} );
        if ( bAnyGroup )
            inoutTarget._vertexGroups.resize( baseVertex, CharacterGeometryConstant::kNoGroup );
        const bool bAnyPart = inoutTarget._triangleParts.empty() == false || source._triangleParts.empty() == false ||
                              trianglePart != CharacterGeometryConstant::kNoPart;
        if ( bAnyPart )
            inoutTarget._triangleParts.resize( targetTriangles, CharacterGeometryConstant::kNoPart );

        for ( uint32 vertex = 0; vertex < sourceVertexCount; ++vertex )
        {
            inoutTarget._positionList.push_back( source._positionList[vertex] );
            if ( bAnyNormal )
                inoutTarget._normalList.push_back( source._normalList.size() == sourceVertexCount ? source._normalList[vertex] : float3::UnitY );
            if ( bAnyUV )
                inoutTarget._uvList.push_back( source._uvList.size() == sourceVertexCount ? source._uvList[vertex] : float2::Zero );
            if ( bAnySkin )
                inoutTarget._skins.push_back( source._skins.size() == sourceVertexCount ? source._skins[vertex] : SkinInfluence{} );
            if ( bAnyGroup )
            {
                uint16 group = CharacterGeometryConstant::kNoGroup;
                if ( source._vertexGroups.size() == sourceVertexCount && source._vertexGroups[vertex] < source._groupNames.size() )
                    group = AppearanceGeometryInternal::getOrCreateGroup( inoutTarget, source._groupNames[source._vertexGroups[vertex]] );
                inoutTarget._vertexGroups.push_back( group );
            }
        }
        for ( const uint32 index : source._indexList )
        {
            inoutTarget._indexList.push_back( baseVertex + index );
        }
        if ( bAnyPart )
        {
            for ( uint32 triangle = 0; triangle < source.getTriangleCount(); ++triangle )
            {
                const bool bSourceHasPart = source._triangleParts.size() == source.getTriangleCount();
                inoutTarget._triangleParts.push_back( trianglePart != CharacterGeometryConstant::kNoPart ? trianglePart
                                                                                                         : ( bSourceHasPart ? source._triangleParts[triangle]
                                                                                                                            : CharacterGeometryConstant::kNoPart ) );
            }
        }
        // 모프는 이름으로 맞춘다. 한쪽에만 있는 모프는 다른 쪽 구간이 0 이다.
        for ( GeometryMorphTarget& targetMorph : inoutTarget._morphs )
        {
            targetMorph._positionDeltas.resize( baseVertex, float3::Zero );
            const GeometryMorphTarget* pSourceMorph = source.findMorph( targetMorph._name );
            for ( uint32 vertex = 0; vertex < sourceVertexCount; ++vertex )
            {
                targetMorph._positionDeltas.push_back( pSourceMorph != nullptr ? pSourceMorph->_positionDeltas[vertex] : float3::Zero );
            }
            // 법선 델타도 한쪽에만 있으면 없는 쪽 구간이 0 이다. 앞쪽에 없다고 건너뛰면 붙이는 순서에 따라 뒤 부품의 델타가 사라진다.
            const bool bSourceNormal = pSourceMorph != nullptr && pSourceMorph->_normalDeltas.size() == sourceVertexCount;
            if ( targetMorph._normalDeltas.empty() == false || bSourceNormal )
            {
                targetMorph._normalDeltas.resize( baseVertex, float3::Zero );
                for ( uint32 vertex = 0; vertex < sourceVertexCount; ++vertex )
                {
                    targetMorph._normalDeltas.push_back( bSourceNormal ? pSourceMorph->_normalDeltas[vertex] : float3::Zero );
                }
            }
        }
        for ( const GeometryMorphTarget& sourceMorph : source._morphs )
        {
            if ( inoutTarget.findMorph( sourceMorph._name ) != nullptr )
                continue;
            GeometryMorphTarget added;
            added._name = sourceMorph._name;
            added._positionDeltas.assign( baseVertex, float3::Zero );
            added._positionDeltas.insert( added._positionDeltas.end(), sourceMorph._positionDeltas.begin(), sourceMorph._positionDeltas.end() );
            if ( sourceMorph._normalDeltas.size() == sourceVertexCount )
            {
                added._normalDeltas.assign( baseVertex, float3::Zero );
                added._normalDeltas.insert( added._normalDeltas.end(), sourceMorph._normalDeltas.begin(), sourceMorph._normalDeltas.end() );
            }
            inoutTarget._morphs.push_back( std::move( added ) );
        }
    }

    void AppearanceGeometry::findBoundaryLoops( const AppearanceGeometry& geometry, vector<vector<uint32>>& outLoops )
    {
        outLoops.clear();
        // 같은 위치의 정점을 하나로 본다. UV 이음매로 갈라진 정점이 가짜 경계를 만들지 않게 하려는 것이다.
        vector<uint32>                weldedList;
        unordered_map<uint64, uint32> edgeCountMap;
        (void)AppearanceGeometryInternal::countWeldedEdges( geometry, weldedList, edgeCountMap ); // 길이 0 모서리는 반대 모서리도 자신이라 경계가 아니다
        // 경계 모서리는 반대 방향 모서리가 없는 것이다. 시작 정점에서 끝 정점으로 잇는다.
        unordered_map<uint32, uint32> nextMap;
        vector<uint32>                starts;
        for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
        {
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                const uint32 from = weldedList[geometry.getCornerVertexIndex( triangle, corner )];
                const uint32 to   = weldedList[geometry.getCornerVertexIndex( triangle, ( corner + 1 ) % 3 )];
                if ( edgeCountMap.find( AppearanceGeometryInternal::makeEdgeKey( to, from ) ) != edgeCountMap.end() )
                    continue;
                if ( nextMap.try_emplace( from, to ).second == false )
                    continue; // 나비 모양(한 정점에 경계 둘)이면 첫 것만 잇는다.
                starts.push_back( from );
            }
        }
        unordered_map<uint32, uint8> visitedMap;
        for ( const uint32 start : starts )
        {
            vector<uint32> loopVertices;
            uint32         current = start;
            for ( size_t step = 0; step <= nextMap.size(); ++step )
            {
                // 이미 지난 정점이면 멈춘다. 시작 정점이 지났으면 빈 고리라 버려진다.
                if ( visitedMap.try_emplace( current, static_cast<uint8>( SW_TRUE ) ).second == false )
                    break;
                loopVertices.push_back( current );
                const auto next = nextMap.find( current );
                if ( next == nextMap.end() )
                    break;
                current = next->second;
            }
            if ( loopVertices.size() >= 3 && current == start )
                outLoops.push_back( std::move( loopVertices ) );
        }
    }

    uint32 AppearanceGeometry::createCaps( const AppearanceGeometry& geometry, AppearanceGeometry& outCap, const vector<uint8>* pVertexOnSeam )
    {
        outCap.clear();
        vector<vector<uint32>> loops;
        findBoundaryLoops( geometry, loops );
        const bool bHasSkin    = geometry.isSkinned();
        uint32     cappedCount = 0;
        for ( const vector<uint32>& loopVertices : loops )
        {
            const bool bOffSeam = pVertexOnSeam != nullptr && ContainerUtil::containsIf( loopVertices, [pVertexOnSeam]( uint32 vertex )
            { return vertex < pVertexOnSeam->size() && ( *pVertexOnSeam )[vertex] != 0; } ) == false;
            if ( bOffSeam )
                continue;
            ++cappedCount;
            float3 center = float3::Zero;
            for ( const uint32 vertex : loopVertices )
            {
                center += geometry._positionList[vertex];
            }
            center *= 1.0f / static_cast<float32>( loopVertices.size() );
            // 뉴웰 법선이다. 경계 감음(원래 면 기준)의 반대가 캡의 바깥쪽이다.
            float3 newell = float3::Zero;
            for ( size_t corner = 0; corner < loopVertices.size(); ++corner )
            {
                const float3& current = geometry._positionList[loopVertices[corner]];
                const float3& next    = geometry._positionList[loopVertices[( corner + 1 ) % loopVertices.size()]];
                newell += ( current - center ).cross( next - center );
            }
            const float3 capNormal = CharacterGeometryUtil::makeUnitOr( -newell, float3::UnitY );
            const float3 tangent   = CharacterGeometryUtil::makeUnitOr( geometry._positionList[loopVertices.front()] - center, float3::UnitX );
            const float3 bitangent = capNormal.cross( tangent );
            float32      radius    = 0.0f;
            for ( const uint32 vertex : loopVertices )
            {
                radius = MathUtil::max( radius, float3::getDistance( geometry._positionList[vertex], center ) );
            }
            const float32 uvScale    = radius > 0.0f ? 0.5f / radius : 0.0f;
            const uint32  baseVertex = outCap.getVertexCount();
            outCap._positionList.push_back( center );
            outCap._normalList.push_back( capNormal );
            outCap._uvList.push_back( float2( 0.5f, 0.5f ) );
            if ( bHasSkin )
                outCap._skins.push_back( geometry._skins[loopVertices.front()] );
            for ( const uint32 vertex : loopVertices )
            {
                const float3 offset = geometry._positionList[vertex] - center;
                outCap._positionList.push_back( geometry._positionList[vertex] );
                outCap._normalList.push_back( capNormal );
                outCap._uvList.push_back( float2( 0.5f + offset.dot( tangent ) * uvScale, 0.5f + offset.dot( bitangent ) * uvScale ) );
                if ( bHasSkin )
                    outCap._skins.push_back( geometry._skins[vertex] );
            }
            const uint32 loopCount = static_cast<uint32>( loopVertices.size() );
            for ( uint32 corner = 0; corner < loopCount; ++corner )
            {
                // 경계 모서리 (a → b) 를 캡은 (b → a) 로 지나야 원래 면과 맞물려 닫힌다.
                const uint32 vertexA = baseVertex + 1 + corner;
                const uint32 vertexB = baseVertex + 1 + ( corner + 1 ) % loopCount;
                outCap._indexList.push_back( vertexB );
                outCap._indexList.push_back( vertexA );
                outCap._indexList.push_back( baseVertex );
            }
        }
        return cappedCount;
    }

    bool AppearanceGeometry::isClosed( const AppearanceGeometry& geometry )
    {
        if ( geometry.getTriangleCount() == 0 )
            return false;
        // 방향 있는 모서리가 각각 한 번, 그 반대가 한 번 있으면 감음까지 맞는 닫힌 면이다.
        vector<uint32>                weldedList;
        unordered_map<uint64, uint32> edgeCountMap;
        if ( AppearanceGeometryInternal::countWeldedEdges( geometry, weldedList, edgeCountMap ) )
            return false;
        for ( const auto& [edgeKey, count] : edgeCountMap )
        {
            const uint32 from              = static_cast<uint32>( edgeKey >> 32 );
            const uint32 to                = static_cast<uint32>( edgeKey & 0xFFFFFFFFu );
            const auto   opposite          = edgeCountMap.find( AppearanceGeometryInternal::makeEdgeKey( to, from ) );
            const bool   bOpenBoundaryEdge = count != 1 || opposite == edgeCountMap.end() || opposite->second != 1;
            if ( bOpenBoundaryEdge )
                return false;
        }
        return true;
    }
} // namespace sw
