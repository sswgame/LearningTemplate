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
            static void makeWeldedVertexMap( const AppearanceGeometry& geometry, vector<uint32>& outListWelded )
            {
                vector<uint32> listPointIndex;
                PositionWelder welder;
                welder.weldAll( span<const float3>{ geometry._listPosition.data(), geometry._listPosition.size() }, listPointIndex );
                // 대표 점 번호는 처음 본 순서로 매겨지므로, 새 번호가 나올 때의 정점이 그 점의 첫 정점이다.
                vector<uint32> listFirstVertex;
                listFirstVertex.reserve( welder.getPointCount() );
                outListWelded.resize( listPointIndex.size() );
                for ( uint32 vertex = 0; vertex < listPointIndex.size(); ++vertex )
                {
                    const uint32 pointIndex = listPointIndex[vertex];
                    if ( pointIndex == listFirstVertex.size() )
                        listFirstVertex.push_back( vertex );
                    outListWelded[vertex] = listFirstVertex[pointIndex];
                }
            }

            /**
             * @brief 용접 정점(@p outListWelded) 기준으로 방향 있는 모서리(시작 → 끝)마다 나온 수를 셉니다.
             * @return 길이 0 모서리(한 위치로 접힌 삼각형)가 있으면 true 입니다. 그래도 모든 모서리를 센다.
             */
            [[nodiscard]] static bool countWeldedEdges( const AppearanceGeometry& geometry, vector<uint32>& outListWelded, unordered_map<uint64, uint32>& outMapEdgeCount )
            {
                makeWeldedVertexMap( geometry, outListWelded );
                outMapEdgeCount.clear();
                bool bDegenerate = false;
                for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
                {
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        const uint32 from = outListWelded[geometry.getCornerVertexIndex( triangle, corner )];
                        const uint32 to   = outListWelded[geometry.getCornerVertexIndex( triangle, ( corner + 1 ) % 3 )];
                        bDegenerate       = bDegenerate || from == to;
                        ++outMapEdgeCount[makeEdgeKey( from, to )];
                    }
                }
                return bDegenerate;
            }

            static uint16 getOrCreateGroup( AppearanceGeometry& inoutTarget, const hashed_string& name )
            {
                const optional<uint16> found = inoutTarget.findGroup( name );
                if ( found.has_value() )
                    return *found;
                inoutTarget._listGroupName.push_back( name );
                return static_cast<uint16>( inoutTarget._listGroupName.size() - 1 );
            }
        };
    } // namespace

    optional<uint32> SkinInfluence::findDominantJoint() const
    {
        optional<uint32> bestJoint;
        float32          bestWeight = 0.0f;
        for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
        {
            if ( _arrWeight[slot] > bestWeight )
            {
                bestWeight = _arrWeight[slot];
                bestJoint  = static_cast<uint32>( _arrJoint[slot] );
            }
        }
        return bestJoint;
    }

    bool AppearanceGeometry::isValid() const
    {
        const size_t vertexCount = _listPosition.size();
        if ( _listIndex.size() % 3 != 0 )
            return false;
        const bool bNormalMismatch             = _listNormal.empty() == false && _listNormal.size() != vertexCount;
        const bool bUVMismatch                 = _listUV.empty() == false && _listUV.size() != vertexCount;
        const bool bSkinMismatch               = _listSkin.empty() == false && _listSkin.size() != vertexCount;
        const bool bGroupMismatch              = _listVertexGroup.empty() == false && _listVertexGroup.size() != vertexCount;
        const bool bPartMismatch               = _listTrianglePart.empty() == false && _listTrianglePart.size() != getTriangleCount();
        const bool bInconsistentGeometryArrays = bNormalMismatch || bUVMismatch || bSkinMismatch || bGroupMismatch || bPartMismatch;
        if ( bInconsistentGeometryArrays )
            return false;
        return hasValidVertexIndices();
    }

    bool AppearanceGeometry::hasValidVertexIndices() const
    {
        const size_t vertexCount = _listPosition.size();
        for ( const uint32 index : _listIndex )
        {
            if ( index >= vertexCount )
                return false;
        }
        for ( const GeometryMorphTarget& morph : _listMorph )
        {
            if ( morph._listPositionDelta.size() != vertexCount )
                return false;
        }
        return true;
    }

    optional<uint16> AppearanceGeometry::findGroup( const hashed_string& name ) const
    {
        return VectorUtil::findIndex<uint16>( _listGroupName, name );
    }

    const GeometryMorphTarget* AppearanceGeometry::findMorph( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&GeometryMorphTarget::_name>( _listMorph, name );
    }

    void AppearanceGeometry::computeVertexNormals()
    {
        CharacterGeometryUtil::computeVertexNormals( _listPosition,
                                                     _listIndex, _listNormal );
    }

    void AppearanceGeometry::clear()
    {
        _listPosition.clear();
        _listNormal.clear();
        _listUV.clear();
        _listIndex.clear();
        _listSkin.clear();
        _listVertexGroup.clear();
        _listGroupName.clear();
        _listTrianglePart.clear();
        _listMorph.clear();
    }

    expected<int32> CharacterBoneArray::addBone( const hashed_string& name, int32 parentIndex, const float4x4& localTransform )
    {
        const int32 boneCount = static_cast<int32>( _listName.size() );
        if ( parentIndex < constant::invalid_index::kInt32 || parentIndex >= boneCount )
            return unexpected( Error{ ErrorType::InvalidArgument, "the parent is not an already-added bone", name.c_str() } );
        // `findBone` 은 첫 일치다 — 같은 이름의 뒤 본은 소켓 · 맞춤이 찾지 못한다(`Skeleton::addBone` 과 같은 규칙).
        if ( findBone( name ).has_value() )
            return unexpected( Error{ ErrorType::InvalidArgument, "a bone with this name already exists", name.c_str() } );
        _listName.push_back( name );
        _listParent.push_back( parentIndex );
        _listLocal.push_back( localTransform );
        _listModel.push_back( parentIndex < 0 ? localTransform : localTransform * _listModel[static_cast<size_t>( parentIndex )] );
        return boneCount;
    }

    optional<uint32> CharacterBoneArray::findBone( const hashed_string& name ) const
    {
        return VectorUtil::findIndex<uint32>( _listName, name );
    }

    optional<float4x4> CharacterBoneArray::findModelTransform( const hashed_string& name ) const
    {
        const optional<uint32> boneIndex = findBone( name );
        if ( boneIndex.has_value() == false || *boneIndex >= _listModel.size() )
            return nullopt;
        return _listModel[*boneIndex];
    }

    void CharacterBoneArray::computeModelTransforms()
    {
        _listModel.resize( _listLocal.size() );
        for ( size_t boneIndex = 0; boneIndex < _listLocal.size(); ++boneIndex )
        {
            const int32 parentIndex = _listParent[boneIndex];
            _listModel[boneIndex]   = parentIndex < 0 ? _listLocal[boneIndex] : _listLocal[boneIndex] * _listModel[static_cast<size_t>( parentIndex )];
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

    void CharacterGeometryUtil::computeVertexNormals( vector_reference<const float3> listPosition, vector_reference<const uint32> listIndex, vector<float3>& outListNormal )
    {
        outListNormal.assign( listPosition.size(), float3::Zero );
        for ( size_t corner = 0; corner + 2 < listIndex.size(); corner += 3 )
        {
            const uint32 indexA = listIndex[corner];
            const uint32 indexB = listIndex[corner + 1];
            const uint32 indexC = listIndex[corner + 2];
            // 외적의 길이가 면적의 두 배라 그대로 더하면 면적 가중이다.
            const float3 faceNormal = ( listPosition[indexB] - listPosition[indexA] ).cross( listPosition[indexC] - listPosition[indexA] );
            outListNormal[indexA] += faceNormal;
            outListNormal[indexB] += faceNormal;
            outListNormal[indexC] += faceNormal;
        }
        for ( float3& normal : outListNormal )
        {
            normal = makeUnitOr( normal, float3::UnitY );
        }
    }

    void AppearanceGeometry::applyMorphs( vector_reference<const BodyMorphWeight> listMorphWeight )
    {
        const uint32 vertexCount     = getVertexCount();
        bool         bNormalsChanged = false;
        for ( const BodyMorphWeight& morphWeight : listMorphWeight )
        {
            const GeometryMorphTarget* pMorph     = findMorph( morphWeight._morph );
            const bool                 bSkipMorph = pMorph == nullptr || pMorph->_listPositionDelta.size() != vertexCount || morphWeight._weight == 0.0f;
            if ( bSkipMorph )
                continue;
            for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
            {
                _listPosition[vertex] += pMorph->_listPositionDelta[vertex] * morphWeight._weight;
            }
            if ( pMorph->_listNormalDelta.size() == vertexCount && _listNormal.size() == vertexCount )
            {
                for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
                {
                    _listNormal[vertex] += pMorph->_listNormalDelta[vertex] * morphWeight._weight;
                }
                bNormalsChanged = true;
            }
        }
        if ( bNormalsChanged == false )
            return;
        for ( float3& normal : _listNormal )
        {
            normal = CharacterGeometryUtil::makeUnitOr( normal, float3::UnitY );
        }
    }

    void AppearanceGeometry::skinToPose( const CharacterBoneArray& bindBones, const CharacterBoneArray& poseBones, AppearanceGeometry& outGeometry ) const
    {
        outGeometry = *this;
        if ( isSkinned() == false || bindBones.getBoneCount() != poseBones.getBoneCount() )
            return;
        vector<float4x4> listSkinMatrix( bindBones.getBoneCount() );
        for ( uint32 boneIndex = 0; boneIndex < bindBones.getBoneCount(); ++boneIndex )
        {
            listSkinMatrix[boneIndex] = bindBones._listModel[boneIndex].inverse() * poseBones._listModel[boneIndex];
        }
        const bool bHasNormal = _listNormal.size() == _listPosition.size();
        for ( uint32 vertex = 0; vertex < getVertexCount(); ++vertex )
        {
            const SkinInfluence& influence = _listSkin[vertex];
            float3               position  = float3::Zero;
            float3               normal    = float3::Zero;
            float32              total     = 0.0f;
            for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
            {
                const float32 weight = influence._arrWeight[slot];
                const uint16  joint  = influence._arrJoint[slot];
                if ( weight <= 0.0f || joint >= listSkinMatrix.size() )
                    continue;
                position += float3::transform( _listPosition[vertex], listSkinMatrix[joint] ) * weight;
                if ( bHasNormal )
                    normal += float3::transformVector( _listNormal[vertex], listSkinMatrix[joint] ) * weight;
                total += weight;
            }
            if ( total <= 0.0f )
                continue;
            outGeometry._listPosition[vertex] = position * ( 1.0f / total );
            if ( bHasNormal )
                outGeometry._listNormal[vertex] = CharacterGeometryUtil::makeUnitOr( normal, _listNormal[vertex] );
        }
    }

    void AppearanceGeometry::extractTriangles( const AppearanceGeometry& source, vector_reference<const uint8> listTriangleSelected, AppearanceGeometry& outGeometry,
                                               vector<uint32>* pOutListVertexRemap )
    {
        outGeometry.clear();
        // 아래는 인덱스와 모프 델타를 정점 번호로 바로 읽는다
        if ( SW_ENSURE( source.hasValidVertexIndices(), "AppearanceGeometry::extractTriangles:원본의 인덱스 · 모프 델타가 정점 수와 맞지 않는다" ) == false )
            return;
        outGeometry._listGroupName   = source._listGroupName;
        const uint32   vertexCount   = source.getVertexCount();
        const uint32   triangleCount = MathUtil::min( source.getTriangleCount(), static_cast<uint32>( listTriangleSelected.size() ) );
        vector<uint32> listRemap( vertexCount, AppearanceGeometryInternal::kNoVertex );
        // 남는 정점은 원래 순서를 유지한다. 다시 분리한 부품이 원본과 같은 정점 번호를 갖게 하려는 것이다.
        for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
        {
            if ( listTriangleSelected[triangle] == 0 )
                continue;
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                listRemap[source.getCornerVertexIndex( triangle, corner )] = 0;
            }
        }
        vector<uint32> listKeptVertex;
        for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
        {
            if ( listRemap[vertex] == AppearanceGeometryInternal::kNoVertex )
                continue;
            listRemap[vertex] = static_cast<uint32>( listKeptVertex.size() );
            listKeptVertex.push_back( vertex );
        }
        for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
        {
            if ( listTriangleSelected[triangle] == 0 )
                continue;
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                outGeometry._listIndex.push_back( listRemap[source.getCornerVertexIndex( triangle, corner )] );
            }
            if ( source._listTrianglePart.size() == source.getTriangleCount() )
                outGeometry._listTrianglePart.push_back( source._listTrianglePart[triangle] );
        }
        const bool bHasNormal = source._listNormal.size() == vertexCount;
        const bool bHasUV     = source._listUV.size() == vertexCount;
        const bool bHasSkin   = source._listSkin.size() == vertexCount;
        const bool bHasGroup  = source._listVertexGroup.size() == vertexCount;
        for ( const uint32 vertex : listKeptVertex )
        {
            outGeometry._listPosition.push_back( source._listPosition[vertex] );
            if ( bHasNormal )
                outGeometry._listNormal.push_back( source._listNormal[vertex] );
            if ( bHasUV )
                outGeometry._listUV.push_back( source._listUV[vertex] );
            if ( bHasSkin )
                outGeometry._listSkin.push_back( source._listSkin[vertex] );
            if ( bHasGroup )
                outGeometry._listVertexGroup.push_back( source._listVertexGroup[vertex] );
        }
        for ( const GeometryMorphTarget& morph : source._listMorph )
        {
            GeometryMorphTarget extracted;
            extracted._name            = morph._name;
            const bool bHasNormalDelta = morph._listNormalDelta.size() == vertexCount;
            for ( const uint32 vertex : listKeptVertex )
            {
                extracted._listPositionDelta.push_back( morph._listPositionDelta[vertex] );
                if ( bHasNormalDelta )
                    extracted._listNormalDelta.push_back( morph._listNormalDelta[vertex] );
            }
            outGeometry._listMorph.push_back( std::move( extracted ) );
        }
        if ( pOutListVertexRemap != nullptr )
            *pOutListVertexRemap = std::move( listRemap );
    }

    void AppearanceGeometry::splitByTriangleMask( const AppearanceGeometry& source, vector_reference<const uint8> listTriangleSevered, AppearanceGeometry& outKept,
                                                  AppearanceGeometry& outSevered )
    {
        // 마스크가 짧으면 남은 삼각형은 남긴다.
        const uint32  triangleCount = source.getTriangleCount();
        vector<uint8> listKept( triangleCount, SW_TRUE );
        vector<uint8> listSevered( triangleCount, SW_FALSE );
        for ( uint32 triangle = 0; triangle < triangleCount && triangle < listTriangleSevered.size(); ++triangle )
        {
            const bool bSevered   = listTriangleSevered[triangle] != 0;
            listKept[triangle]    = bSevered ? SW_FALSE : SW_TRUE;
            listSevered[triangle] = bSevered ? SW_TRUE : SW_FALSE;
        }
        extractTriangles( source, listKept, outKept );
        extractTriangles( source, listSevered, outSevered );
    }

    void AppearanceGeometry::appendGeometry( AppearanceGeometry& inoutTarget, const AppearanceGeometry& source, uint16 trianglePart )
    {
        if ( SW_ENSURE( source.hasValidVertexIndices(), "AppearanceGeometry::appendGeometry:원본의 인덱스 · 모프 델타가 정점 수와 맞지 않는다" ) == false )
            return;
        const uint32 baseVertex        = inoutTarget.getVertexCount();
        const uint32 sourceVertexCount = source.getVertexCount();
        const uint32 targetTriangles   = inoutTarget.getTriangleCount();
        // 선택 필드는 한쪽에만 있어도 맞춰 채운다(없는 쪽은 기본값).
        const bool bAnyNormal = inoutTarget._listNormal.empty() == false || source._listNormal.empty() == false;
        const bool bAnyUV     = inoutTarget._listUV.empty() == false || source._listUV.empty() == false;
        const bool bAnySkin   = inoutTarget._listSkin.empty() == false || source._listSkin.empty() == false;
        const bool bAnyGroup  = inoutTarget._listVertexGroup.empty() == false || source._listVertexGroup.empty() == false;
        if ( bAnyNormal )
            inoutTarget._listNormal.resize( baseVertex, float3::UnitY );
        if ( bAnyUV )
            inoutTarget._listUV.resize( baseVertex, float2::Zero );
        if ( bAnySkin )
            inoutTarget._listSkin.resize( baseVertex, SkinInfluence{} );
        if ( bAnyGroup )
            inoutTarget._listVertexGroup.resize( baseVertex, CharacterGeometryConstant::kNoGroup );
        const bool bAnyPart = inoutTarget._listTrianglePart.empty() == false || source._listTrianglePart.empty() == false ||
                              trianglePart != CharacterGeometryConstant::kNoPart;
        if ( bAnyPart )
            inoutTarget._listTrianglePart.resize( targetTriangles, CharacterGeometryConstant::kNoPart );

        for ( uint32 vertex = 0; vertex < sourceVertexCount; ++vertex )
        {
            inoutTarget._listPosition.push_back( source._listPosition[vertex] );
            if ( bAnyNormal )
                inoutTarget._listNormal.push_back( source._listNormal.size() == sourceVertexCount ? source._listNormal[vertex] : float3::UnitY );
            if ( bAnyUV )
                inoutTarget._listUV.push_back( source._listUV.size() == sourceVertexCount ? source._listUV[vertex] : float2::Zero );
            if ( bAnySkin )
                inoutTarget._listSkin.push_back( source._listSkin.size() == sourceVertexCount ? source._listSkin[vertex] : SkinInfluence{} );
            if ( bAnyGroup )
            {
                uint16 group = CharacterGeometryConstant::kNoGroup;
                if ( source._listVertexGroup.size() == sourceVertexCount && source._listVertexGroup[vertex] < source._listGroupName.size() )
                    group = AppearanceGeometryInternal::getOrCreateGroup( inoutTarget, source._listGroupName[source._listVertexGroup[vertex]] );
                inoutTarget._listVertexGroup.push_back( group );
            }
        }
        for ( const uint32 index : source._listIndex )
        {
            inoutTarget._listIndex.push_back( baseVertex + index );
        }
        if ( bAnyPart )
        {
            for ( uint32 triangle = 0; triangle < source.getTriangleCount(); ++triangle )
            {
                const bool bSourceHasPart = source._listTrianglePart.size() == source.getTriangleCount();
                inoutTarget._listTrianglePart.push_back( trianglePart != CharacterGeometryConstant::kNoPart ? trianglePart
                                                                                                            : ( bSourceHasPart ? source._listTrianglePart[triangle]
                                                                                                                               : CharacterGeometryConstant::kNoPart ) );
            }
        }
        // 모프는 이름으로 맞춘다. 한쪽에만 있는 모프는 다른 쪽 구간이 0 이다.
        for ( GeometryMorphTarget& targetMorph : inoutTarget._listMorph )
        {
            targetMorph._listPositionDelta.resize( baseVertex, float3::Zero );
            const GeometryMorphTarget* pSourceMorph = source.findMorph( targetMorph._name );
            for ( uint32 vertex = 0; vertex < sourceVertexCount; ++vertex )
            {
                targetMorph._listPositionDelta.push_back( pSourceMorph != nullptr ? pSourceMorph->_listPositionDelta[vertex] : float3::Zero );
            }
            // 법선 델타도 한쪽에만 있으면 없는 쪽 구간이 0 이다. 앞쪽에 없다고 건너뛰면 붙이는 순서에 따라 뒤 부품의 델타가 사라진다.
            const bool bSourceNormal = pSourceMorph != nullptr && pSourceMorph->_listNormalDelta.size() == sourceVertexCount;
            if ( targetMorph._listNormalDelta.empty() == false || bSourceNormal )
            {
                targetMorph._listNormalDelta.resize( baseVertex, float3::Zero );
                for ( uint32 vertex = 0; vertex < sourceVertexCount; ++vertex )
                {
                    targetMorph._listNormalDelta.push_back( bSourceNormal ? pSourceMorph->_listNormalDelta[vertex] : float3::Zero );
                }
            }
        }
        for ( const GeometryMorphTarget& sourceMorph : source._listMorph )
        {
            if ( inoutTarget.findMorph( sourceMorph._name ) != nullptr )
                continue;
            GeometryMorphTarget added;
            added._name = sourceMorph._name;
            added._listPositionDelta.assign( baseVertex, float3::Zero );
            added._listPositionDelta.insert( added._listPositionDelta.end(), sourceMorph._listPositionDelta.begin(), sourceMorph._listPositionDelta.end() );
            if ( sourceMorph._listNormalDelta.size() == sourceVertexCount )
            {
                added._listNormalDelta.assign( baseVertex, float3::Zero );
                added._listNormalDelta.insert( added._listNormalDelta.end(), sourceMorph._listNormalDelta.begin(), sourceMorph._listNormalDelta.end() );
            }
            inoutTarget._listMorph.push_back( std::move( added ) );
        }
    }

    void AppearanceGeometry::findBoundaryLoops( const AppearanceGeometry& geometry, vector<vector<uint32>>& outListLoop )
    {
        outListLoop.clear();
        // 같은 위치의 정점을 하나로 본다. UV 이음매로 갈라진 정점이 가짜 경계를 만들지 않게 하려는 것이다.
        vector<uint32>                listWelded;
        unordered_map<uint64, uint32> mapEdgeCount;
        (void)AppearanceGeometryInternal::countWeldedEdges( geometry, listWelded, mapEdgeCount ); // 길이 0 모서리는 반대 모서리도 자신이라 경계가 아니다
        // 경계 모서리는 반대 방향 모서리가 없는 것이다. 시작 정점에서 끝 정점으로 잇는다.
        unordered_map<uint32, uint32> mapNext;
        vector<uint32>                listStart;
        for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
        {
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                const uint32 from = listWelded[geometry.getCornerVertexIndex( triangle, corner )];
                const uint32 to   = listWelded[geometry.getCornerVertexIndex( triangle, ( corner + 1 ) % 3 )];
                if ( ContainerUtil::contains( mapEdgeCount, AppearanceGeometryInternal::makeEdgeKey( to, from ) ) )
                    continue;
                if ( mapNext.try_emplace( from, to ).second == false )
                    continue; // 나비 모양(한 정점에 경계 둘)이면 첫 것만 잇는다.
                listStart.push_back( from );
            }
        }
        unordered_map<uint32, uint8> mapVisited;
        for ( const uint32 start : listStart )
        {
            vector<uint32> listLoopVertex;
            uint32         current = start;
            for ( size_t step = 0; step <= mapNext.size(); ++step )
            {
                // 이미 지난 정점이면 멈춘다. 시작 정점이 지났으면 빈 고리라 버려진다.
                if ( mapVisited.try_emplace( current, static_cast<uint8>( SW_TRUE ) ).second == false )
                    break;
                listLoopVertex.push_back( current );
                const auto next = mapNext.find( current );
                if ( next == mapNext.end() )
                    break;
                current = next->second;
            }
            if ( listLoopVertex.size() >= 3 && current == start )
                outListLoop.push_back( std::move( listLoopVertex ) );
        }
    }

    uint32 AppearanceGeometry::createCaps( const AppearanceGeometry& geometry, AppearanceGeometry& outCap, const vector<uint8>* pListSeamVertexFlag )
    {
        outCap.clear();
        vector<vector<uint32>> listLoop;
        findBoundaryLoops( geometry, listLoop );
        const bool bHasSkin    = geometry.isSkinned();
        uint32     cappedCount = 0;
        for ( const vector<uint32>& listLoopVertex : listLoop )
        {
            const bool bOffSeam = pListSeamVertexFlag != nullptr && ContainerUtil::containsIf( listLoopVertex, [pListSeamVertexFlag]( uint32 vertex )
            { return vertex < pListSeamVertexFlag->size() && ( *pListSeamVertexFlag )[vertex] != 0; } ) == false;
            if ( bOffSeam )
                continue;
            ++cappedCount;
            float3 center = float3::Zero;
            for ( const uint32 vertex : listLoopVertex )
            {
                center += geometry._listPosition[vertex];
            }
            center *= 1.0f / static_cast<float32>( listLoopVertex.size() );
            // 뉴웰 법선이다. 경계 감음(원래 면 기준)의 반대가 캡의 바깥쪽이다.
            float3 newell = float3::Zero;
            for ( size_t corner = 0; corner < listLoopVertex.size(); ++corner )
            {
                const float3& current = geometry._listPosition[listLoopVertex[corner]];
                const float3& next    = geometry._listPosition[listLoopVertex[( corner + 1 ) % listLoopVertex.size()]];
                newell += ( current - center ).cross( next - center );
            }
            const float3 capNormal = CharacterGeometryUtil::makeUnitOr( -newell, float3::UnitY );
            const float3 tangent   = CharacterGeometryUtil::makeUnitOr( geometry._listPosition[listLoopVertex.front()] - center, float3::UnitX );
            const float3 bitangent = capNormal.cross( tangent );
            float32      radius    = 0.0f;
            for ( const uint32 vertex : listLoopVertex )
            {
                radius = MathUtil::max( radius, float3::getDistance( geometry._listPosition[vertex], center ) );
            }
            const float32 uvScale    = radius > 0.0f ? 0.5f / radius : 0.0f;
            const uint32  baseVertex = outCap.getVertexCount();
            outCap._listPosition.push_back( center );
            outCap._listNormal.push_back( capNormal );
            outCap._listUV.push_back( float2( 0.5f, 0.5f ) );
            if ( bHasSkin )
                outCap._listSkin.push_back( geometry._listSkin[listLoopVertex.front()] );
            for ( const uint32 vertex : listLoopVertex )
            {
                const float3 offset = geometry._listPosition[vertex] - center;
                outCap._listPosition.push_back( geometry._listPosition[vertex] );
                outCap._listNormal.push_back( capNormal );
                outCap._listUV.push_back( float2( 0.5f + offset.dot( tangent ) * uvScale, 0.5f + offset.dot( bitangent ) * uvScale ) );
                if ( bHasSkin )
                    outCap._listSkin.push_back( geometry._listSkin[vertex] );
            }
            const uint32 loopCount = static_cast<uint32>( listLoopVertex.size() );
            for ( uint32 corner = 0; corner < loopCount; ++corner )
            {
                // 경계 모서리 (a → b) 를 캡은 (b → a) 로 지나야 원래 면과 맞물려 닫힌다.
                const uint32 vertexA = baseVertex + 1 + corner;
                const uint32 vertexB = baseVertex + 1 + ( corner + 1 ) % loopCount;
                outCap._listIndex.push_back( vertexB );
                outCap._listIndex.push_back( vertexA );
                outCap._listIndex.push_back( baseVertex );
            }
        }
        return cappedCount;
    }

    bool AppearanceGeometry::isClosed( const AppearanceGeometry& geometry )
    {
        if ( geometry.getTriangleCount() == 0 )
            return false;
        // 방향 있는 모서리가 각각 한 번, 그 반대가 한 번 있으면 감음까지 맞는 닫힌 면이다.
        vector<uint32>                listWelded;
        unordered_map<uint64, uint32> mapEdgeCount;
        if ( AppearanceGeometryInternal::countWeldedEdges( geometry, listWelded, mapEdgeCount ) )
            return false;
        for ( const auto& [edgeKey, count] : mapEdgeCount )
        {
            const uint32 from              = static_cast<uint32>( edgeKey >> 32 );
            const uint32 to                = static_cast<uint32>( edgeKey & 0xFFFFFFFFu );
            const auto   opposite          = mapEdgeCount.find( AppearanceGeometryInternal::makeEdgeKey( to, from ) );
            const bool   bOpenBoundaryEdge = count != 1 || opposite == mapEdgeCount.end() || opposite->second != 1;
            if ( bOpenBoundaryEdge )
                return false;
        }
        return true;
    }
} // namespace sw
