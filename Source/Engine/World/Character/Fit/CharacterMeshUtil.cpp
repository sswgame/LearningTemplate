#include "pch.h"

#include "Engine/World/Character/Fit/CharacterMeshUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/BakeStepList.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/BodyShapeSet.h"
#include "Engine/World/Character/Fit/FitSolver.h"
#include "Engine/World/Character/Fit/SurfaceBVH.h"
#include "Engine/World/Character/Fit/SurfaceBinding.h"

namespace sw
{
    namespace
    {
        struct CharacterMeshUtilInternal
        {
            static constexpr int32 kVisibleBitsPerWord = 32;

            /** @brief 베이크하는 가중치(0 이 아닌 것)를 받은 타깃이면 true 입니다. */
            static bool isBaked( const hashed_string& name, vector_reference<const RigNamedWeight> listMorphWeight )
            {
                return ContainerUtil::containsIf( listMorphWeight, [&name]( const RigNamedWeight& weight )
                { return weight._name == name && weight._weight != 0.0f; } );
            }

            /** @brief 부품 하나가 병합에 들어갈 수 있는지 봅니다. 못 들어가면 그 까닭(대상은 부품 이름)입니다. */
            [[nodiscard]] static expected<void> validateMergePart( const MeshMergePart& part )
            {
                if ( part._pMesh == nullptr )
                    return unexpected( Error{ Error::Type::InvalidArgument, "a merge part has no mesh", part._name.c_str() } );
                if ( part._pMesh->findVertexAnimation() != nullptr )
                    return unexpected( Error{ Error::Type::Unsupported, "a merge part has a vertex animation table - merge needs skinned or static meshes", part._name.c_str() } );
                return {};
            }

            /** @brief 피팅 형상 · 결과가 원본 메시와 같은 크기인지 봅니다. 아니면 까닭을 남기고 false 입니다. */
            [[nodiscard]] static bool matchesSource( const Mesh& source, const AppearanceGeometry& welded, const FitPartResult& fit )
            {
                const uint32 indexCount        = source.getIndexCount();
                const bool   bGeometryMismatch = welded._listIndex.size() != indexCount || welded.getVertexCount() != fit._listVertexDelta.size();
                const bool   bTriangleMismatch = fit._triangleCount != indexCount / 3 || fit._listVisibleBit.size() * kVisibleBitsPerWord < fit._triangleCount;
                if ( bGeometryMismatch == false && bTriangleMismatch == false )
                    return true;
                SW_LOG_ERROR_ID( "CharacterMeshUtil.FitResultDoesNot", "Fit result does not match its mesh (%# indices, %# welded, %# deltas, %# triangles) - the baked mesh is not made", indexCount,
                                 welded.getVertexCount(), static_cast<uint32>( fit._listVertexDelta.size() ), fit._triangleCount );
                return false;
            }

            /** @brief 모서리(정점)마다 구울 모프 오프셋(위치 · 노멀)을 채웁니다. 가중치가 0 이거나 없는 타깃은 건너뜁니다. */
            static void accumulateMorphOffsets( const Mesh& source, vector_reference<const RigNamedWeight> listMorphWeight, vector<float3>& outListPositionOffset,
                                                vector<float3>& outListNormalOffset )
            {
                const uint32 vertexCount = source.getVertexCount();
                for ( const RigNamedWeight& weight : listMorphWeight )
                {
                    const optional<uint32> targetIndex = source.findMorphTargetIndex( weight._name );
                    if ( targetIndex.has_value() == false || weight._weight == 0.0f )
                        continue;
                    for ( const MeshMorphTarget::Delta& delta : source.getMorphTargets()[*targetIndex]._listDelta )
                    {
                        if ( delta._vertexIndex >= vertexCount )
                            continue;
                        outListPositionOffset[delta._vertexIndex] += delta._position * weight._weight;
                        outListNormalOffset[delta._vertexIndex] += delta._normal * weight._weight;
                    }
                }
            }

            /**
             * @brief 남는 삼각형을 순서대로 옮기고, 그 삼각형이 쓰는 정점에 오프셋과 피팅 델타를 얹어 처음 쓰인 순서로 모읍니다(구간은 연속한 인덱스 범위라 순서를 지키면 구간도 연속이다).
             * @param pWelded 피팅을 쓸 때만 있습니다(@p pFit 과 함께 있거나 함께 없습니다).
             * @param outListBakedIndex 남은 삼각형의 새 인덱스입니다(원본 삼각형 순서).
             * @param outListNewIndex 원본 정점 번호마다 새 번호입니다. 남은 삼각형이 쓰지 않는 정점은 `constant::InvalidIndex::kUint32` 입니다.
             * @param outListTriangleKept 원본 삼각형마다 남았으면 SW_TRUE 입니다(구간 범위를 옮길 때 쓴다).
             */
            static void bakeVertices( const Mesh& source, const vector<float3>& listPositionOffset, const vector<float3>& listNormalOffset, const AppearanceGeometry* pWelded,
                                      const FitPartResult* pFit, vector<MeshVertex>& outListBaked, vector<MeshSkinVertex>& outListBakedSkin, vector<uint32>& outListBakedIndex,
                                      vector<uint32>& outListNewIndex, vector<uint8>& outListTriangleKept )
            {
                const vector<MeshVertex>&     listVertex    = source.getCPUView().getVertices();
                const vector<uint32>&         listIndex     = source.getIndices();
                const uint32                  triangleCount = source.getIndexCount() / 3;
                const bool                    bUseFit       = pWelded != nullptr && pFit != nullptr;
                const bool                    bSkinned      = source.hasSkin();
                const vector<MeshSkinVertex>& listSkin      = source.getSkinVertices();
                outListNewIndex.assign( source.getVertexCount(), constant::InvalidIndex::kUint32 );
                outListTriangleKept.assign( triangleCount, SW_FALSE );
                outListBaked.reserve( source.getVertexCount() );
                outListBakedIndex.reserve( source.getIndexCount() );
                if ( bSkinned )
                    outListBakedSkin.reserve( source.getVertexCount() );
                for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
                {
                    if ( bUseFit && pFit->isTriangleVisible( triangle ) == false )
                        continue;
                    outListTriangleKept[triangle] = SW_TRUE;
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        const uint32 cornerIndex = triangle * 3 + corner;
                        const uint32 vertexIndex = listIndex[cornerIndex];
                        if ( outListNewIndex[vertexIndex] != constant::InvalidIndex::kUint32 )
                        {
                            outListBakedIndex.push_back( outListNewIndex[vertexIndex] );
                            continue;
                        }
                        MeshVertex vertex   = listVertex[vertexIndex];
                        float3     position = vertex.getPosition() + listPositionOffset[vertexIndex];
                        // 형상 정점은 위치로 합친 것이라 같은 정점을 쓰는 모서리는 모두 같은 형상 정점이다 — 처음 쓰인 모서리로 찾는다.
                        if ( bUseFit )
                            position += pFit->_listVertexDelta[pWelded->_listIndex[cornerIndex]];
                        const float3 normal = CharacterGeometryUtil::makeUnitOr( vertex.getNormal() + listNormalOffset[vertexIndex], vertex.getNormal() );
                        vertex.setPosition( position );
                        vertex.setNormal( normal );
                        outListNewIndex[vertexIndex] = static_cast<uint32>( outListBaked.size() );
                        outListBakedIndex.push_back( outListNewIndex[vertexIndex] );
                        outListBaked.push_back( vertex );
                        if ( bSkinned )
                            outListBakedSkin.push_back( listSkin[vertexIndex] );
                    }
                }
            }

            /** @brief 구간(인덱스 범위)을 남은 삼각형의 인덱스로 옮깁니다 — 구간 앞에서 남은 모서리 수가 새 시작, 구간 안에서 남은 모서리 수가 새 길이입니다. */
            static vector<MeshSection> remapSections( const Mesh& source, const vector<uint8>& listTriangleKept )
            {
                // 남은 모서리 수의 앞 합 — 삼각형 t 앞에서 남은 모서리가 listKeptBefore[t] 개다.
                const uint32   triangleCount = static_cast<uint32>( listTriangleKept.size() );
                vector<uint32> listKeptBefore( triangleCount + 1, 0u );
                for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
                {
                    listKeptBefore[triangle + 1] = listKeptBefore[triangle] + ( listTriangleKept[triangle] == SW_TRUE ? 3u : 0u );
                }
                vector<MeshSection> listSection;
                listSection.reserve( source.getSections().size() );
                for ( const MeshSection& section : source.getSections() )
                {
                    // 구간은 메시가 삼각형 단위 · 범위 안으로 검사했다(`Mesh::setSections`).
                    const uint32 firstTriangle = section._firstIndex / 3;
                    const uint32 endTriangle   = ( section._firstIndex + section._indexCount ) / 3;
                    MeshSection  baked         = section;
                    baked._firstIndex          = listKeptBefore[firstTriangle];
                    baked._indexCount          = listKeptBefore[endTriangle] - listKeptBefore[firstTriangle];
                    listSection.push_back( baked );
                }
                return listSection;
            }

            /** @brief 베이크하지 않은 모프 타깃을 남은 정점 번호로 옮깁니다. */
            static vector<MeshMorphTarget> remapKeptMorphTargets( const Mesh& source, vector_reference<const RigNamedWeight> listMorphWeight, const vector<uint32>& listNewIndex )
            {
                const uint32            vertexCount = source.getVertexCount();
                vector<MeshMorphTarget> listMorphTarget;
                listMorphTarget.reserve( source.getMorphTargetCount() );
                for ( const MeshMorphTarget& target : source.getMorphTargets() )
                {
                    if ( isBaked( target._name, listMorphWeight ) )
                        continue;
                    MeshMorphTarget kept;
                    kept._name = target._name;
                    kept._listDelta.reserve( target._listDelta.size() );
                    for ( const MeshMorphTarget::Delta& delta : target._listDelta )
                    {
                        if ( delta._vertexIndex >= vertexCount || listNewIndex[delta._vertexIndex] == constant::InvalidIndex::kUint32 )
                            continue;
                        MeshMorphTarget::Delta moved = delta;
                        moved._vertexIndex           = listNewIndex[delta._vertexIndex];
                        kept._listDelta.push_back( moved );
                    }
                    listMorphTarget.push_back( std::move( kept ) );
                }
                return listMorphTarget;
            }

            /** @brief 부품을 검사하고 스킨 유무 · 본 배치 · 역 바인드가 같은지 봅니다 — 합친 메시는 팔레트가 한 벌이라 바인드가 다른 부품을 함께 그릴 수 없다. 아니면 그 까닭입니다. */
            [[nodiscard]] static expected<void> validateMergeParts( vector_reference<const MeshMergePart> listPart )
            {
                for ( const MeshMergePart& part : listPart )
                {
                    expected<void> checked = validateMergePart( part );
                    if ( checked.has_value() == false )
                        return checked;
                }
                const Mesh& first    = *listPart[0]._pMesh;
                const bool  bSkinned = first.hasSkin();
                for ( const MeshMergePart& part : listPart )
                {
                    if ( part._socketBone.has_value() )
                    {
                        // 강체 부품은 첫 부품이 준 뼈대의 본 하나를 따른다. 제 스킨이 있으면 그 가중치를 말없이 버리게 되므로 받지 않는다.
                        const bool bRigid = bSkinned && part._pMesh->hasSkin() == false;
                        if ( bRigid == false || *part._socketBone >= first.getSkinBoneCount() )
                            return unexpected( Error{ Error::Type::InvalidArgument, "a socket part needs a skinned first part, no skin of its own and a socket bone of the first part's skeleton", part._name.c_str() } );
                        continue;
                    }
                    const bool bMixedSkin = part._pMesh->hasSkin() != bSkinned || ( bSkinned && part._pMesh->getSkinBinding().hasSameLayout( first.getSkinBinding() ) == false );
                    if ( bMixedSkin )
                        return unexpected( Error{ Error::Type::InvalidArgument, "a merge part differs from the first part in skin or bone layout - parts merge within one skeleton only", part._name.c_str() } );
                }
                return {};
            }

            /** @brief 정점의 위치 · 노멀 · 탄젠트를 변환합니다. 탄젠트 w(손잡이 · 이음매 값)는 그대로입니다. */
            static void transformVertex( const float4x4& matrix, MeshVertex& inoutVertex )
            {
                const float3 oldNormal  = inoutVertex.getNormal();
                const float3 oldTangent = inoutVertex.getTangent();
                const float3 position   = float3::transform( inoutVertex.getPosition(), matrix );
                const float3 normal     = CharacterGeometryUtil::makeUnitOr( float3::transformVector( oldNormal, matrix ), oldNormal );
                const float3 tangent    = CharacterGeometryUtil::makeUnitOr( float3::transformVector( oldTangent, matrix ), oldTangent );
                inoutVertex.setPosition( position );
                inoutVertex.setNormal( normal );
                inoutVertex.setTangent( tangent );
            }

            /** @brief 모프 차이(위치 · 노멀)를 변환의 방향 성분으로 옮깁니다. */
            static void transformMorphDelta( const float4x4& matrix, MeshMorphTarget::Delta& inoutDelta )
            {
                inoutDelta._position = float3::transformVector( inoutDelta._position, matrix );
                inoutDelta._normal   = float3::transformVector( inoutDelta._normal, matrix );
            }

            /** @brief 병합의 조각 하나입니다 — 부품의 메시 전체(LOD 0)이거나 고른 구간 하나의 인덱스 범위이고, 그 조각이 들어갈 머티리얼 그룹입니다. */
            struct MergePiece
            {
                MeshMergeSource    _source{}; ///< 훅에 넘기는 이름 · 머티리얼(조각의 것)
                hashed_string      _group{};
                uint32             _partIndex{ 0 };
                uint32             _firstIndex{ 0 };
                uint32             _indexCount{ 0 };
                MeshViewVisibility _visibility{ MeshViewVisibility::Both };
            };

            /**
             * @brief 부품을 조각으로 펴고 조각마다 머티리얼 그룹을 정합니다. 그룹(구간)은 처음 나온 순서이고 @p outListGroup 은 그룹마다 처음 나온 조각입니다.
             * @return 고른 구간이 메시에 없거나, 그룹이 비거나, 한 그룹에 시점 가시성이 섞이면 그 까닭입니다.
             */
            [[nodiscard]] static expected<void> collectMergePieces( vector_reference<const MeshMergePart> listPart, const IMeshMerger* pMerger, vector<MergePiece>& outListPiece,
                                                                    vector<MergePiece>& outListGroup )
            {
                outListPiece.clear();
                outListGroup.clear();
                for ( size_t partIndex = 0; partIndex < listPart.size(); ++partIndex )
                {
                    const MeshMergePart& part = listPart[partIndex];
                    MergePiece           piece;
                    piece._partIndex = static_cast<uint32>( partIndex );
                    if ( part._listSection.empty() )
                    {
                        piece._source._name     = part._name;
                        piece._source._material = part._material;
                        piece._indexCount       = part._pMesh->getIndexCount();
                        outListPiece.push_back( piece );
                    }
                    for ( const MeshMergePart::SectionSelection& pick : part._listSection )
                    {
                        const optional<uint32> sectionIndex = part._pMesh->findSectionIndex( pick._source );
                        if ( sectionIndex.has_value() == false )
                            return unexpected( Error{ Error::Type::NotFound, "a merge part has no section of that name", part._name.c_str() }.appendDetail( "." ).appendDetail( pick._source.c_str() ) );
                        const MeshSection& section = part._pMesh->getSections()[*sectionIndex];
                        piece._source._name        = pick._name;
                        piece._source._material    = pick._material;
                        piece._firstIndex          = section._firstIndex;
                        piece._indexCount          = section._indexCount;
                        piece._visibility          = section._personVisibility;
                        outListPiece.push_back( piece );
                    }
                }
                for ( MergePiece& piece : outListPiece )
                {
                    piece._group = pMerger != nullptr ? pMerger->getMaterialGroup( piece._source ) : piece._source._name;
                    if ( piece._group.empty() )
                        return unexpected( Error{ Error::Type::InvalidArgument, "a merge piece got an empty material group", piece._source._name.c_str() } );
                    const MergePiece* pKnown = VectorUtil::findBy<&MergePiece::_group>( outListGroup, piece._group );
                    if ( pKnown == nullptr )
                    {
                        outListGroup.push_back( piece );
                    }
                    else if ( pMerger == nullptr )
                    {
                        // 훅이 없으면 조각 이름이 구간 이름이다 — 겹치면 다른 머티리얼의 조각이 한 구간에 섞인다.
                        return unexpected( Error{ Error::Type::AlreadyExists, "a merge piece name is used twice", piece._group.c_str() } );
                    }
                    else if ( pKnown->_visibility != piece._visibility )
                    {
                        // 구간 하나는 가시성 하나다 — 1 인칭에서 숨는 조각과 아닌 조각을 한 구간에 넣으면 어느 쪽인지 모른다.
                        return unexpected( Error{ Error::Type::InvalidArgument, "a merge group mixes person visibility", piece._group.c_str() } );
                    }
                }
                return {};
            }

            /**
             * @brief 조각이 쓰는 정점만 처음 쓰인 순서로 이어 붙이고(훅이 있으면 UV 를 옮긴다) 인덱스를 새 번호로 옮깁니다. 고르지 않은 구간의 정점은 빠진다.
             * @param outListNewIndex 부품 정점 번호 → 합친 정점 번호(조각이 쓰지 않은 정점은 무효)입니다. 스킨 · 모프가 이것으로 따라 옮긴다.
             */
            static void appendPieceGeometry( const MergePiece& piece, const Mesh& mesh, const IMeshMerger* pMerger, vector<MeshVertex>& inoutListVertex, vector<uint32>& inoutListIndex,
                                             vector<uint32>& outListNewIndex )
            {
                outListNewIndex.assign( mesh.getVertexCount(), constant::InvalidIndex::kUint32 );
                const vector<uint32>&     listIndex  = mesh.getIndices();
                const vector<MeshVertex>& listVertex = mesh.getCPUView().getVertices();
                for ( uint32 corner = piece._firstIndex; corner < piece._firstIndex + piece._indexCount; ++corner )
                {
                    const uint32 index = listIndex[corner];
                    if ( outListNewIndex[index] == constant::InvalidIndex::kUint32 )
                    {
                        outListNewIndex[index] = static_cast<uint32>( inoutListVertex.size() );
                        MeshVertex vertex      = listVertex[index];
                        if ( pMerger != nullptr )
                            vertex.setUV( pMerger->remapUV( piece._source, vertex.getUV() ) );
                        inoutListVertex.push_back( vertex );
                    }
                    inoutListIndex.push_back( outListNewIndex[index] );
                }
            }

            /**
             * @brief 모프 타깃을 이름으로 합칩니다 — 없는 부품은 0 이라 조각이 가져온 정점의 차이만 옮겨 담는다.
             * @param pRestTransform 강체 부품이면 정점을 옮긴 쉬는 변환입니다(차이도 같이 돌린다). 아니면 nullptr 입니다.
             */
            static void mergeMorphTargets( const Mesh& mesh, const vector<uint32>& listNewIndex, const float4x4* pRestTransform, vector<MeshMorphTarget>& inoutListTarget )
            {
                for ( const MeshMorphTarget& target : mesh.getMorphTargets() )
                {
                    MeshMorphTarget* pMerged = VectorUtil::findBy<&MeshMorphTarget::_name>( inoutListTarget, target._name );
                    if ( pMerged == nullptr )
                    {
                        MeshMorphTarget created;
                        created._name = target._name;
                        inoutListTarget.push_back( std::move( created ) );
                        pMerged = &inoutListTarget.back();
                    }
                    for ( MeshMorphTarget::Delta delta : target._listDelta )
                    {
                        if ( delta._vertexIndex >= listNewIndex.size() || listNewIndex[delta._vertexIndex] == constant::InvalidIndex::kUint32 )
                            continue;
                        delta._vertexIndex = listNewIndex[delta._vertexIndex];
                        if ( pRestTransform != nullptr )
                            transformMorphDelta( *pRestTransform, delta );
                        pMerged->_listDelta.push_back( delta );
                    }
                }
            }

            /**
             * @brief 메시의 정점 · 삼각형을 용접 번호로 이은 형상을 만듭니다. 모프 타깃은 담지 않습니다(부르는 쪽이 펴거나 건다).
             * @param listVertexToWelded @p mesh 의 용접 번호 표(`MeshWeldTable::_listVertexToWelded`)입니다.
             */
            static void weldMesh( const Mesh& mesh, const vector<uint32>& listVertexToWelded, AppearanceGeometry& outGeometry )
            {
                outGeometry.clear();
                const vector<MeshVertex>&     listVertex = mesh.getCPUView().getVertices();
                const vector<MeshSkinVertex>& listSkin   = mesh.getSkinVertices();
                const bool                    bSkinned   = mesh.hasSkin();
                SW_ASSERT( listVertexToWelded.size() == listVertex.size() );
                // 노멀 · UV · 스킨은 그 위치의 첫 정점 것이다. 번호는 처음 본 순서라 새 번호는 곧 다음 형상 정점 번호다.
                for ( size_t vertexIndex = 0; vertexIndex < listVertex.size(); ++vertexIndex )
                {
                    const MeshVertex& vertex = listVertex[vertexIndex];
                    if ( listVertexToWelded[vertexIndex] < outGeometry.getVertexCount() )
                        continue;
                    outGeometry._listPosition.push_back( vertex.getPosition() );
                    outGeometry._listNormal.push_back( vertex.getNormal() );
                    outGeometry._listUV.push_back( vertex.getUV() );
                    if ( bSkinned )
                        outGeometry._listSkin.push_back( listSkin[vertexIndex] );
                }
                // 삼각형은 메시의 삼각형 순서 그대로다(삼각형 i 가 메시의 삼각형 i — 피팅 가시성 · 절단이 그 번호로 읽는다).
                outGeometry._listIndex.reserve( mesh.getIndexCount() );
                for ( const uint32 index : mesh.getIndices() )
                {
                    outGeometry._listIndex.push_back( listVertexToWelded[index] );
                }
            }
        };
    } // namespace

    void CharacterMeshUtil::makeWeldedGeometry( const Mesh& mesh, AppearanceGeometry& outGeometry )
    {
        const vector<MeshMorphTarget>& listTarget = mesh.getMorphTargets();
        const MeshWeldTable&           bakedTable = mesh.getWeldTable();
        const MeshWeldTable            builtTable = bakedTable.isEmpty() ? MeshWeldTable::make( mesh.getCPUView().getVertices(), listTarget ) : MeshWeldTable{};
        const MeshWeldTable&           weldTable  = bakedTable.isEmpty() ? builtTable : bakedTable;
        CharacterMeshUtilInternal::weldMesh( mesh, weldTable._listVertexToWelded, outGeometry );
        // 모프 타깃 — 메시는 움직이는 정점만 담는다(희소). 형상 정점 수만큼 편다.
        const uint32 weldedCount = outGeometry.getVertexCount();
        outGeometry._listMorph.resize( listTarget.size() );
        for ( size_t targetIndex = 0; targetIndex < listTarget.size(); ++targetIndex )
        {
            AppearanceGeometry::MorphTarget& morph = outGeometry._listMorph[targetIndex];
            morph._name                            = listTarget[targetIndex]._name;
            morph._listPositionDelta.assign( weldedCount, float3{} );
            morph._listNormalDelta.assign( weldedCount, float3{} );
            for ( const uint32 deltaIndex : weldTable._listMorphFirstDelta[targetIndex] )
            {
                const MeshMorphTarget::Delta& delta  = listTarget[targetIndex]._listDelta[deltaIndex];
                const uint32                  welded = weldTable._listVertexToWelded[delta._vertexIndex];
                morph._listPositionDelta[welded]     = delta._position;
                morph._listNormalDelta[welded]       = delta._normal;
            }
        }
    }

    bool CharacterMeshUtil::tryMakeMorphedWeldedGeometry( const Mesh& mesh, vector_reference<const RigNamedWeight> listMorphWeight, AppearanceGeometry& outGeometry )
    {
        outGeometry.clear();
        const MeshWeldTable& weldTable = mesh.getWeldTable();
        if ( weldTable.isEmpty() )
            return false;
        CharacterMeshUtilInternal::weldMesh( mesh, weldTable._listVertexToWelded, outGeometry );
        bool bMorphed = false;
        for ( const RigNamedWeight& weight : listMorphWeight )
        {
            const optional<uint32> targetIndex = mesh.findMorphTargetIndex( weight._name );
            if ( targetIndex.has_value() == false || weight._weight == 0.0f )
                continue;
            const vector<MeshMorphTarget::Delta>& listDelta = mesh.getMorphTargets()[*targetIndex]._listDelta;
            for ( const uint32 deltaIndex : weldTable._listMorphFirstDelta[*targetIndex] )
            {
                const MeshMorphTarget::Delta& delta  = listDelta[deltaIndex];
                const uint32                  welded = weldTable._listVertexToWelded[delta._vertexIndex];
                outGeometry._listPosition[welded] += delta._position * weight._weight;
                outGeometry._listNormal[welded] += delta._normal * weight._weight;
            }
            bMorphed = true;
        }
        if ( bMorphed == false )
            return true;
        for ( float3& normal : outGeometry._listNormal )
        {
            normal = CharacterGeometryUtil::makeUnitOr( normal, float3::UnitY );
        }
        return true;
    }

    shared_ptr<Mesh> CharacterMeshUtil::createBakedMesh( const Mesh& source, vector_reference<const RigNamedWeight> listMorphWeight, const AppearanceGeometry* pWelded,
                                                         const FitPartResult* pFit )
    {
        using Internal           = CharacterMeshUtilInternal;
        const uint32 vertexCount = source.getVertexCount();
        if ( ( pWelded != nullptr ) != ( pFit != nullptr ) )
        {
            SW_LOG_ERROR_ID( "CharacterMeshUtil.BakedMeshNeedsBoth", "A baked mesh needs both the welded geometry and its fit result, or neither" );
            return nullptr;
        }
        const bool bUseFit = pWelded != nullptr && pFit != nullptr;
        if ( bUseFit && Internal::matchesSource( source, *pWelded, *pFit ) == false )
            return nullptr;

        vector<float3> listPositionOffset( vertexCount, float3{} );
        vector<float3> listNormalOffset( vertexCount, float3{} );
        Internal::accumulateMorphOffsets( source, listMorphWeight, listPositionOffset, listNormalOffset );

        vector<uint32>         listNewIndex;
        vector<uint8>          listTriangleKept;
        vector<MeshVertex>     listBaked;
        vector<uint32>         listBakedIndex;
        vector<MeshSkinVertex> listBakedSkin;
        Internal::bakeVertices( source, listPositionOffset, listNormalOffset, pWelded, pFit, listBaked, listBakedSkin, listBakedIndex, listNewIndex, listTriangleKept );
        vector<MeshSection>     listSection     = Internal::remapSections( source, listTriangleKept );
        vector<MeshMorphTarget> listMorphTarget = Internal::remapKeptMorphTargets( source, listMorphWeight, listNewIndex );

        shared_ptr<Mesh> baked = Mesh::create( MeshCPUAccess::Keep );
        // 위치가 바뀌었으므로 탄젠트를 다시 구한다. 번호는 남은 정점 안이다(위에서 만들었다).
        (void)baked->setGeometry( std::move( listBaked ), std::move( listBakedIndex ) );
        const bool bSkin = source.hasSkin() == false || baked->setSkin( std::move( listBakedSkin ), source.getSkinBinding() );
        if ( bSkin == false )
            return nullptr; // 메시가 까닭을 남겼다
        if ( baked->setMorphTargets( std::move( listMorphTarget ) ) == false || baked->setSections( std::move( listSection ) ) == false )
            return nullptr;
        // 원본의 용접 번호 표를 옮긴다 — 절단이 이 사본을 실행 중에 다시 용접하지 않는다.
        baked->inheritWeldTable( source, listNewIndex );
        baked->setGPUMorphEnabled( source.isGPUMorphEnabled() );
        return baked;
    }

    uint32 BodySurfaceTransfer::transfer( const BakeStepKey<BodySurfaceTransfer>& /*key*/, const Mesh& body, Mesh& inoutGarment, float32 maxDistance )
    {
        const uint32 garmentVertexCount = inoutGarment.getVertexCount();
        if ( body.hasSkin() == false )
        {
            SW_LOG_ERROR_ID( "CharacterMeshUtil.BodySurfaceTransferNeeds", "Body surface transfer needs a skinned body mesh - the garment is left as it is" );
            return garmentVertexCount;
        }
        AppearanceGeometry bodyGeometry;
        CharacterMeshUtil::makeWeldedGeometry( body, bodyGeometry );
        SurfaceBVH bodySurface;
        bodySurface.build( bodyGeometry._listPosition, bodyGeometry._listIndex );

        // 장비는 모서리마다 한 점 — 같은 자리의 모서리는 같은 몸 위치에 묶이므로 이음매가 벌어지지 않는다.
        AppearanceGeometry garment;
        garment._listPosition.reserve( garmentVertexCount );
        for ( const MeshVertex& vertex : inoutGarment.getCPUView().getVertices() )
        {
            garment._listPosition.push_back( vertex.getPosition() );
        }
        vector<SurfaceBinding> listBinding;
        SurfaceBinding::bindPoints( bodyGeometry, bodySurface, garment._listPosition, maxDistance, listBinding );
        SurfaceBinding::transferMorphs( bodyGeometry, listBinding, garment );
        SurfaceBinding::transferSkinWeights( bodyGeometry, listBinding, garment );

        const uint32 unboundCount = static_cast<uint32>(
            ContainerUtil::countIf( listBinding, []( const SurfaceBinding& binding )
        { return binding._bBound == SW_FALSE; } ) );
        // 묶이지 않은 정점은 장비의 원래 스킨(없으면 첫 본)을 지킨다 — 가중치 0 으로 두면 스키닝이 원점으로 접는다. 그 수는 부르는 쪽이 오류로 알린다.
        vector<MeshSkinVertex> listSkin = inoutGarment.hasSkin() ? inoutGarment.getSkinVertices() : vector<MeshSkinVertex>( garmentVertexCount );
        for ( uint32 vertex = 0; vertex < garmentVertexCount && vertex < garment._listSkin.size(); ++vertex )
        {
            if ( listBinding[vertex]._bBound == SW_TRUE )
                listSkin[vertex] = garment._listSkin[vertex];
        }
        // 모프 — 장비에만 있는 타깃은 그대로, 몸에서 온 이름은 옮긴 것으로(움직이는 정점만 담는다).
        vector<MeshMorphTarget> listTarget;
        for ( const MeshMorphTarget& target : inoutGarment.getMorphTargets() )
        {
            if ( garment.findMorph( target._name ) == nullptr )
                listTarget.push_back( target );
        }
        for ( const AppearanceGeometry::MorphTarget& morph : garment._listMorph )
        {
            MeshMorphTarget target;
            target._name = morph._name;
            for ( uint32 vertex = 0; vertex < garmentVertexCount && vertex < morph._listPositionDelta.size(); ++vertex )
            {
                const float3 normalDelta = vertex < morph._listNormalDelta.size() ? morph._listNormalDelta[vertex] : float3{};
                const bool   bMoves      = morph._listPositionDelta[vertex].getLengthSquared() > 0.0f || normalDelta.getLengthSquared() > 0.0f;
                if ( bMoves )
                    target._listDelta.push_back( MeshMorphTarget::Delta{ vertex, morph._listPositionDelta[vertex], normalDelta } );
            }
            listTarget.push_back( std::move( target ) );
        }
        // 옷의 원래 뼈 번호가 몸 본 수 밖이면 스킨이 거절된다. 그때는 모든 정점을 묶지 못한 것으로 알린다(setSkin 이 까닭을 남겼다).
        if ( inoutGarment.setSkin( std::move( listSkin ), body.getSkinBinding() ) == false || inoutGarment.setMorphTargets( std::move( listTarget ) ) == false )
            return garmentVertexCount;
        return unboundCount;
    }

    expected<CharacterMeshUtil::MergeResult> CharacterMeshUtil::mergeMeshes( vector_reference<const MeshMergePart> listPart, const IMeshMerger* pMerger )
    {
        using Internal = CharacterMeshUtilInternal;
        if ( listPart.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "nothing to merge" } );

        // 부품을 검사하고 스킨 유무 · 본 배치 · 역 바인드가 같은지 본다 — 섞이면 한 메시로 스키닝할 수 없다.
        const expected<void> valid = Internal::validateMergeParts( listPart );
        if ( valid.has_value() == false )
            return unexpected( valid.error() );
        const Mesh& first    = *listPart[0]._pMesh;
        const bool  bSkinned = first.hasSkin();

        // 그룹(구간)은 처음 나온 순서이고, 같은 그룹의 조각은 입력 순서로 이어 붙는다.
        vector<Internal::MergePiece> listPiece;
        vector<Internal::MergePiece> listGroup;
        const expected<void>         collected = Internal::collectMergePieces( listPart, pMerger, listPiece, listGroup );
        if ( collected.has_value() == false )
            return unexpected( collected.error() );

        vector<MeshVertex>      listVertex;
        vector<uint32>          listIndex;
        vector<MeshSkinVertex>  listSkin;
        vector<MeshMorphTarget> listTarget;
        vector<MeshSection>     listSection;
        vector<uint32>          listNewIndex;
        bool                    bAnyGPUMorph = false;
        MergeResult             result;
        result._listPart.reserve( listPart.size() );
        for ( const MeshMergePart& part : listPart )
        {
            result._listPart.push_back( MergeResult::PartRange{ part._name, part._socketBone, part._restTransform, {} } );
        }
        for ( const Internal::MergePiece& group : listGroup )
        {
            MeshSection section;
            section._name             = group._group;
            section._firstIndex       = static_cast<uint32>( listIndex.size() );
            section._personVisibility = group._visibility;
            for ( const Internal::MergePiece& piece : listPiece )
            {
                if ( piece._group != group._group )
                    continue;
                const MeshMergePart& part        = listPart[piece._partIndex];
                const Mesh&          mesh        = *part._pMesh;
                const uint32         firstVertex = static_cast<uint32>( listVertex.size() );
                const uint32         firstIndex  = static_cast<uint32>( listIndex.size() );
                bAnyGPUMorph                     = bAnyGPUMorph || mesh.isGPUMorphEnabled();
                Internal::appendPieceGeometry( piece, mesh, pMerger, listVertex, listIndex, listNewIndex );
                result._listPart[piece._partIndex]._listRange.push_back( MergeResult::PartRange::Range{ firstVertex, static_cast<uint32>( listVertex.size() ) - firstVertex, firstIndex,
                                                                                                        static_cast<uint32>( listIndex.size() ) - firstIndex } );
                const bool bRigid = part._socketBone.has_value();
                if ( bRigid )
                {
                    // 쉬는 자리로 옮기고 소켓 본 하나에 가중치 1 로 묶는다. 바인드 자세에서 그 자리에 있고 본을 따라 강체로 움직인다.
                    MeshSkinVertex rigid;
                    rigid._arrJoint[0] = static_cast<uint16>( *part._socketBone );
                    listSkin.resize( listVertex.size(), rigid );
                    for ( size_t vertex = firstVertex; vertex < listVertex.size(); ++vertex )
                    {
                        Internal::transformVertex( part._restTransform, listVertex[vertex] );
                    }
                }
                else if ( bSkinned )
                {
                    // 합친 메시의 역 바인드는 첫 부품의 것 하나다 — 쓰는 본의 바인드 자세가 다른 부품은 그 자세로 옮긴다.
                    const bool                 bRebind    = mesh.getSkinBinding().matchesForVertices( first.getSkinBinding(), mesh.getSkinVertices() ) == false;
                    expected<vector<float4x4>> listRebind = bRebind ? mesh.getSkinBinding().makeRebindMatrices( first.getSkinBinding() ) : expected<vector<float4x4>>{ vector<float4x4>{} };
                    if ( listRebind.has_value() == false )
                        return unexpected( listRebind.error() );
                    listSkin.resize( listVertex.size() );
                    for ( size_t vertex = 0; vertex < listNewIndex.size(); ++vertex )
                    {
                        const uint32 newIndex = listNewIndex[vertex];
                        if ( newIndex == constant::InvalidIndex::kUint32 )
                            continue;
                        listSkin[newIndex] = mesh.getSkinVertices()[vertex];
                        if ( bRebind )
                            MeshSkinBinding::skinVertex( *listRebind, listSkin[newIndex], listVertex[newIndex] );
                    }
                }
                Internal::mergeMorphTargets( mesh, listNewIndex, bRigid ? &part._restTransform : nullptr, listTarget );
            }
            section._indexCount = static_cast<uint32>( listIndex.size() ) - section._firstIndex;
            listSection.push_back( section );
        }
        if ( listIndex.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "every merge part is empty - there is nothing to draw" } );

        shared_ptr<Mesh> merged = Mesh::create( MeshCPUAccess::Keep );
        // 조각마다 검사된 번호를 합친 정점 번호로 옮겼다 — 합친 정점 안이다.
        if ( pMerger != nullptr )
            (void)merged->setGeometry( std::move( listVertex ), std::move( listIndex ) ); // UV 를 옮겼을 수 있으므로 탄젠트를 다시 구한다
        else
            (void)merged->setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) );
        if ( bSkinned && merged->setSkin( std::move( listSkin ), first.getSkinBinding() ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the merged skin was refused (see the log above)" } );
        if ( merged->setMorphTargets( std::move( listTarget ) ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the merged morph targets were refused (see the log above)" } );
        if ( merged->setSections( std::move( listSection ) ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the merged sections were refused (see the log above)" } );
        merged->setGPUMorphEnabled( bAnyGPUMorph );

        result._mesh = std::move( merged );
        return result;
    }

    expected<shared_ptr<Mesh>> CharacterMeshUtil::MergeResult::extractPart( const hashed_string& partName ) const
    {
        using Internal         = CharacterMeshUtilInternal;
        const PartRange* pPart = VectorUtil::findBy<&PartRange::_name>( _listPart, partName );
        if ( _mesh == nullptr || pPart == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "the merged mesh has no part of that name", partName.c_str() } );

        const bool                bRigid      = pPart->_socketBone.has_value();
        const bool                bKeepSkin   = bRigid == false && _mesh->hasSkin();
        const float4x4            inverseRest = pPart->_restTransform.inverse();
        const vector<MeshVertex>& listSource  = _mesh->getCPUView().getVertices();
        vector<MeshVertex>        listVertex;
        vector<uint32>            listIndex;
        vector<MeshSkinVertex>    listSkin;
        vector<uint32>            listNewIndex( _mesh->getVertexCount(), constant::InvalidIndex::kUint32 );
        for ( const PartRange::Range& range : pPart->_listRange )
        {
            for ( uint32 vertex = range._firstVertex; vertex < range._firstVertex + range._vertexCount; ++vertex )
            {
                listNewIndex[vertex] = static_cast<uint32>( listVertex.size() );
                listVertex.push_back( listSource[vertex] );
                if ( bRigid )
                    Internal::transformVertex( inverseRest, listVertex.back() );
                if ( bKeepSkin )
                    listSkin.push_back( _mesh->getSkinVertices()[vertex] );
            }
            for ( uint32 corner = range._firstIndex; corner < range._firstIndex + range._indexCount; ++corner )
            {
                listIndex.push_back( listNewIndex[_mesh->getIndices()[corner]] ); // 조각의 인덱스는 그 조각의 정점 범위 안이다(`PartRange::Range`)
            }
        }
        if ( listIndex.empty() )
            return unexpected( Error{ Error::Type::NotFound, "the part has no triangles in the merged mesh", partName.c_str() } );

        vector<MeshMorphTarget> listTarget = Internal::remapKeptMorphTargets( *_mesh, vector_reference<const RigNamedWeight>{}, listNewIndex );
        for ( MeshMorphTarget& target : listTarget )
        {
            for ( MeshMorphTarget::Delta& delta : target._listDelta )
            {
                if ( bRigid )
                    Internal::transformMorphDelta( inverseRest, delta );
            }
        }

        shared_ptr<Mesh> part = Mesh::create( MeshCPUAccess::Keep );
        (void)part->setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) ); // 번호는 방금 옮긴 정점 안이다
        const bool bSkin = bKeepSkin == false || part->setSkin( std::move( listSkin ), _mesh->getSkinBinding() );
        if ( bSkin == false || part->setMorphTargets( std::move( listTarget ) ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the extracted part was refused (see the log above)", partName.c_str() } );
        part->setGPUMorphEnabled( _mesh->isGPUMorphEnabled() );
        return part;
    }
} // namespace sw
