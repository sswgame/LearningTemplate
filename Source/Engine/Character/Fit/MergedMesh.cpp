#include "pch.h"

#include "Engine/Character/Fit/MergedMesh.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Character/Fit/AppearanceGeometry.h"
#include "Engine/Character/Fit/FitSolver.h"

namespace sw
{
    namespace
    {
        struct MeshMergerInternal
        {
            static hashed_string getMaterialGroup( const MeshMergeSource& source, const IMeshMergeHooks* pHooks )
            {
                return pHooks != nullptr ? pHooks->getMaterialGroup( source ) : source._material;
            }

            /** @brief 부품 하나를 병합 직전 형태로 만듭니다. 피팅 델타, 쉬는 변환, 소켓 본 연결, UV 이동을 적용한 뒤 보이는 삼각형만 남깁니다. */
            static void prepareSource( const MeshMergeSource& source, const IMeshMergeHooks* pHooks, AppearanceGeometry& outPrepared )
            {
                AppearanceGeometry transformed = *source._pGeometry;
                const uint32       vertexCount = transformed.getVertexCount();
                if ( source._pFit != nullptr && source._pFit->_listVertexDelta.size() == vertexCount )
                {
                    for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
                    {
                        transformed._listPosition[vertex] += source._pFit->_listVertexDelta[vertex];
                    }
                }
                if ( source._socketBone.has_value() )
                {
                    for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
                    {
                        transformed._listPosition[vertex] = float3::transform( transformed._listPosition[vertex], source._restTransform );
                    }
                    for ( float3& normal : transformed._listNormal )
                    {
                        normal = CharacterGeometryUtil::makeUnitOr( float3::transformVector( normal, source._restTransform ), normal );
                    }
                    for ( GeometryMorphTarget& morph : transformed._listMorph )
                    {
                        for ( float3& delta : morph._listPositionDelta )
                        {
                            delta = float3::transformVector( delta, source._restTransform );
                        }
                    }
                    SkinInfluence rigid;
                    rigid._arrJoint[0]  = static_cast<uint16>( *source._socketBone );
                    rigid._arrWeight[0] = 1.0f;
                    transformed._listSkin.assign( vertexCount, rigid );
                }
                if ( pHooks != nullptr )
                {
                    for ( float2& uv : transformed._listUV )
                    {
                        uv = pHooks->remapUV( source, uv );
                    }
                }
                vector<uint8> listVisible( transformed.getTriangleCount(), SW_TRUE );
                if ( source._pFit != nullptr )
                {
                    for ( uint32 triangle = 0; triangle < transformed.getTriangleCount(); ++triangle )
                    {
                        listVisible[triangle] = source._pFit->isTriangleVisible( triangle ) ? SW_TRUE : SW_FALSE;
                    }
                }
                transformed._listTrianglePart.clear();
                AppearanceGeometry::extractTriangles( transformed, listVisible, outPrepared );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<void> MergedMesh::merge( vector_reference<const MeshMergeSource> listSource, const IMeshMergeHooks* pHooks, MergedMesh& outMerged )
    {
        outMerged = MergedMesh{};
        if ( listSource.empty() )
            return {};
        const uint32 skeletonID = listSource[0]._skeletonID;
        // 소켓 부품은 `prepareSource` 가 소켓 본 가중치 1 로 묶으므로 스킨이 있는 쪽이다.
        const auto isSkinned = []( const MeshMergeSource& source )
        { return source._socketBone.has_value() || source._pGeometry->_listSkin.empty() == false; };
        bool bFirstSkinned = false;
        for ( const MeshMergeSource& source : listSource )
        {
            if ( source._pGeometry == nullptr || source._pGeometry->isValid() == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a merge part has no valid geometry", source._name.c_str() } );
            // 애니메이션 단위가 다르면 포즈 버퍼가 다르므로 한 형상으로 그릴 수 없다.
            if ( source._skeletonID != skeletonID )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a merge part belongs to another skeleton (animation unit); parts merge within one unit only", source._name.c_str() } );
            // 섞으면 `appendGeometry` 가 스킨 없는 부품에 가중치 0 을 채워 그 정점이 스키닝에서 원점으로 접힌다(`CharacterMeshUtil::mergeMeshes` 와 같은 거절).
            if ( &source == &listSource[0] )
                bFirstSkinned = isSkinned( source );
            else if ( isSkinned( source ) != bFirstSkinned )
                return unexpected( Error{ ErrorKind::InvalidArgument, "merge parts mix skinned and unskinned geometry", source._name.c_str() } );
        }
        outMerged._skeletonID = skeletonID;

        // 머티리얼 그룹은 처음 나온 순서이고, 그룹 안의 부품은 입력 순서다.
        vector<hashed_string> listGroup;
        vector<hashed_string> listSourceGroup( listSource.size() );
        for ( size_t sourceIndex = 0; sourceIndex < listSource.size(); ++sourceIndex )
        {
            const hashed_string group    = MeshMergerInternal::getMaterialGroup( listSource[sourceIndex], pHooks );
            listSourceGroup[sourceIndex] = group;
            VectorUtil::addUnique( listGroup, group );
        }
        outMerged._listPart.resize( listSource.size() );
        for ( const hashed_string& group : listGroup )
        {
            MergedSection section;
            section._materialGroup = group;
            section._indexStart    = static_cast<uint32>( outMerged._geometry._listIndex.size() );
            for ( size_t sourceIndex = 0; sourceIndex < listSource.size(); ++sourceIndex )
            {
                if ( listSourceGroup[sourceIndex] != group )
                    continue;
                const MeshMergeSource& source = listSource[sourceIndex];
                AppearanceGeometry     prepared;
                MeshMergerInternal::prepareSource( source, pHooks, prepared );
                MergedPartRange& range = outMerged._listPart[sourceIndex];
                range._name            = source._name;
                range._restTransform   = source._restTransform;
                range._socketBone      = source._socketBone;
                range._vertexStart     = outMerged._geometry.getVertexCount();
                range._vertexCount     = prepared.getVertexCount();
                AppearanceGeometry::appendGeometry( outMerged._geometry, prepared, static_cast<uint16>( sourceIndex ) );
            }
            section._indexCount = static_cast<uint32>( outMerged._geometry._listIndex.size() ) - section._indexStart;
            outMerged._listSection.push_back( section );
        }
        return {};
    }

    bool MergedMesh::extractPart( const MergedMesh& merged, const hashed_string& partName, AppearanceGeometry& outGeometry )
    {
        uint32 partIndex = 0;
        while ( partIndex < merged._listPart.size() && merged._listPart[partIndex]._name != partName )
        {
            ++partIndex;
        }
        if ( partIndex == merged._listPart.size() )
            return false;
        const AppearanceGeometry& geometry = merged._geometry;
        vector<uint8>             listSelected( geometry.getTriangleCount(), SW_FALSE );
        for ( uint32 triangle = 0; triangle < geometry.getTriangleCount() && triangle < geometry._listTrianglePart.size(); ++triangle )
        {
            listSelected[triangle] = geometry._listTrianglePart[triangle] == partIndex ? SW_TRUE : SW_FALSE;
        }
        AppearanceGeometry::extractTriangles( geometry, listSelected, outGeometry );
        outGeometry._listTrianglePart.clear();
        const MergedPartRange& range = merged._listPart[partIndex];
        if ( range._socketBone.has_value() == false )
            return true;
        // 강체 부품은 쉬는 변환의 역으로 부품 공간에 되돌려 놓고 소켓 본 연결을 푼다.
        const float4x4 inverseRest = range._restTransform.inverse();
        for ( float3& position : outGeometry._listPosition )
        {
            position = float3::transform( position, inverseRest );
        }
        for ( float3& normal : outGeometry._listNormal )
        {
            normal = CharacterGeometryUtil::makeUnitOr( float3::transformVector( normal, inverseRest ), normal );
        }
        for ( GeometryMorphTarget& morph : outGeometry._listMorph )
        {
            for ( float3& delta : morph._listPositionDelta )
            {
                delta = float3::transformVector( delta, inverseRest );
            }
        }
        outGeometry._listSkin.clear();
        return true;
    }
} // namespace sw
