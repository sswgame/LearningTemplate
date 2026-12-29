#include "pch.h"

#include "Engine/World/Character/Fit/CharacterMeshUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Spatial/PositionWelder.h"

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
            static bool isBaked( const hashed_string& name, vector_reference<const BodyMorphWeight> morphWeights )
            {
                return ContainerUtil::containsIf( morphWeights, [&name]( const BodyMorphWeight& weight )
                { return weight._morph == name && weight._weight != 0.0f; } );
            }

            /** @brief 부품 하나가 병합에 들어갈 수 있는지 봅니다. 못 들어가면 그 까닭(대상은 부품 이름)입니다. */
            [[nodiscard]] static expected<void> validateMergePart( const MeshMergePart& part )
            {
                if ( part._pMesh == nullptr )
                    return unexpected( Error{ ErrorType::InvalidArgument, "a merge part has no mesh", part._name.c_str() } );
                if ( part._pMesh->findVertexAnimation() != nullptr )
                    return unexpected( Error{ ErrorType::Unsupported, "a merge part has a vertex animation table - merge needs skinned or static meshes", part._name.c_str() } );
                return {};
            }

            /** @brief 피팅 형상 · 결과가 원본 메시와 같은 크기인지 봅니다. 아니면 까닭을 남기고 false 입니다. */
            [[nodiscard]] static bool matchesSource( const Mesh& source, const AppearanceGeometry& welded, const FitPartResult& fit )
            {
                const uint32 indexCount        = source.getIndexCount();
                const bool   bGeometryMismatch = welded._indices.size() != indexCount || welded.getVertexCount() != fit._vertexDeltas.size();
                const bool   bTriangleMismatch = fit._triangleCount != indexCount / 3 || fit._visibleBits.size() * kVisibleBitsPerWord < fit._triangleCount;
                if ( bGeometryMismatch == false && bTriangleMismatch == false )
                    return true;
                SW_LOG_ERROR_ID( "CharacterMeshUtil.FitResultDoesNot", "Fit result does not match its mesh (%# indices, %# welded, %# deltas, %# triangles) - the baked mesh is not made", indexCount,
                                 welded.getVertexCount(), static_cast<uint32>( fit._vertexDeltas.size() ), fit._triangleCount );
                return false;
            }

            /** @brief 모서리(정점)마다 구울 모프 오프셋(위치 · 노멀)을 채웁니다. 가중치가 0 이거나 없는 타깃은 건너뜁니다. */
            static void accumulateMorphOffsets( const Mesh& source, vector_reference<const BodyMorphWeight> morphWeights, vector<float3>& outPositionOffsets,
                                                vector<float3>& outNormalOffsets )
            {
                const uint32 vertexCount = source.getVertexCount();
                for ( const BodyMorphWeight& weight : morphWeights )
                {
                    const optional<uint32> targetIndex = source.findMorphTargetIndex( weight._morph );
                    if ( targetIndex.has_value() == false || weight._weight == 0.0f )
                        continue;
                    for ( const MeshMorphDelta& delta : source.getMorphTargets()[*targetIndex]._deltas )
                    {
                        if ( delta._vertexIndex >= vertexCount )
                            continue;
                        outPositionOffsets[delta._vertexIndex] += delta._position * weight._weight;
                        outNormalOffsets[delta._vertexIndex] += delta._normal * weight._weight;
                    }
                }
            }

            /**
             * @brief 남는 삼각형을 순서대로 옮기고, 그 삼각형이 쓰는 정점에 오프셋과 피팅 델타를 얹어 처음 쓰인 순서로 모읍니다(구간은 연속한 인덱스 범위라 순서를 지키면 구간도 연속이다).
             * @param pWelded 피팅을 쓸 때만 있습니다(@p pFit 과 함께 있거나 함께 없습니다).
             * @param outBakedIndices 남은 삼각형의 새 인덱스입니다(원본 삼각형 순서).
             * @param outNewIndices 원본 정점 번호마다 새 번호입니다. 남은 삼각형이 쓰지 않는 정점은 `constant::invalid_index::kUint32` 입니다.
             * @param outTriangleKeptList 원본 삼각형마다 남았으면 SW_TRUE 입니다(구간 범위를 옮길 때 쓴다).
             */
            static void bakeVertices( const Mesh& source, const vector<float3>& positionOffsets, const vector<float3>& normalOffsets, const AppearanceGeometry* pWelded,
                                      const FitPartResult* pFit, vector<MeshVertex>& outBakedList, vector<MeshSkinVertex>& outBakedSkins, vector<uint32>& outBakedIndices,
                                      vector<uint32>& outNewIndices, vector<uint8>& outTriangleKeptList )
            {
                const vector<MeshVertex>&     vertices      = source.getCPUView().getVertices();
                const vector<uint32>&         indices       = source.getIndices();
                const uint32                  triangleCount = source.getIndexCount() / 3;
                const bool                    bUseFit       = pWelded != nullptr && pFit != nullptr;
                const bool                    bSkinned      = source.hasSkin();
                const vector<MeshSkinVertex>& skins         = source.getSkinVertices();
                outNewIndices.assign( source.getVertexCount(), constant::invalid_index::kUint32 );
                outTriangleKeptList.assign( triangleCount, SW_FALSE );
                outBakedList.reserve( source.getVertexCount() );
                outBakedIndices.reserve( source.getIndexCount() );
                if ( bSkinned )
                    outBakedSkins.reserve( source.getVertexCount() );
                for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
                {
                    if ( bUseFit && pFit->isTriangleVisible( triangle ) == false )
                        continue;
                    outTriangleKeptList[triangle] = SW_TRUE;
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        const uint32 cornerIndex = triangle * 3 + corner;
                        const uint32 vertexIndex = indices[cornerIndex];
                        if ( outNewIndices[vertexIndex] != constant::invalid_index::kUint32 )
                        {
                            outBakedIndices.push_back( outNewIndices[vertexIndex] );
                            continue;
                        }
                        MeshVertex vertex   = vertices[vertexIndex];
                        float3     position = vertex.getPosition() + positionOffsets[vertexIndex];
                        // 형상 정점은 위치로 합친 것이라 같은 정점을 쓰는 모서리는 모두 같은 형상 정점이다 — 처음 쓰인 모서리로 찾는다.
                        if ( bUseFit )
                            position += pFit->_vertexDeltas[pWelded->_indices[cornerIndex]];
                        const float3 normal = CharacterGeometryUtil::makeUnitOr( vertex.getNormal() + normalOffsets[vertexIndex], vertex.getNormal() );
                        vertex.setPosition( position );
                        vertex.setNormal( normal );
                        outNewIndices[vertexIndex] = static_cast<uint32>( outBakedList.size() );
                        outBakedIndices.push_back( outNewIndices[vertexIndex] );
                        outBakedList.push_back( vertex );
                        if ( bSkinned )
                            outBakedSkins.push_back( skins[vertexIndex] );
                    }
                }
            }

            /** @brief 구간(인덱스 범위)을 남은 삼각형의 인덱스로 옮깁니다 — 구간 앞에서 남은 모서리 수가 새 시작, 구간 안에서 남은 모서리 수가 새 길이입니다. */
            static vector<MeshSection> remapSections( const Mesh& source, const vector<uint8>& triangleKeptList )
            {
                // 남은 모서리 수의 앞 합 — 삼각형 t 앞에서 남은 모서리가 keptBeforeList[t] 개다.
                const uint32   triangleCount = static_cast<uint32>( triangleKeptList.size() );
                vector<uint32> keptBeforeList( triangleCount + 1, 0u );
                for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
                {
                    keptBeforeList[triangle + 1] = keptBeforeList[triangle] + ( triangleKeptList[triangle] == SW_TRUE ? 3u : 0u );
                }
                vector<MeshSection> sections;
                sections.reserve( source.getSections().size() );
                for ( const MeshSection& section : source.getSections() )
                {
                    // 구간은 메시가 삼각형 단위 · 범위 안으로 검사했다(`Mesh::setSections`).
                    const uint32 firstTriangle = section._firstIndex / 3;
                    const uint32 endTriangle   = ( section._firstIndex + section._indexCount ) / 3;
                    MeshSection  baked         = section;
                    baked._firstIndex          = keptBeforeList[firstTriangle];
                    baked._indexCount          = keptBeforeList[endTriangle] - keptBeforeList[firstTriangle];
                    sections.push_back( baked );
                }
                return sections;
            }

            /** @brief 베이크하지 않은 모프 타깃을 남은 정점 번호로 옮깁니다. */
            static vector<MeshMorphTarget> remapKeptMorphTargets( const Mesh& source, vector_reference<const BodyMorphWeight> morphWeights, const vector<uint32>& newIndices )
            {
                const uint32            vertexCount = source.getVertexCount();
                vector<MeshMorphTarget> morphTargets;
                morphTargets.reserve( source.getMorphTargetCount() );
                for ( const MeshMorphTarget& target : source.getMorphTargets() )
                {
                    if ( isBaked( target._name, morphWeights ) )
                        continue;
                    MeshMorphTarget kept;
                    kept._name = target._name;
                    kept._deltas.reserve( target._deltas.size() );
                    for ( const MeshMorphDelta& delta : target._deltas )
                    {
                        if ( delta._vertexIndex >= vertexCount || newIndices[delta._vertexIndex] == constant::invalid_index::kUint32 )
                            continue;
                        MeshMorphDelta moved = delta;
                        moved._vertexIndex   = newIndices[delta._vertexIndex];
                        kept._deltas.push_back( moved );
                    }
                    morphTargets.push_back( std::move( kept ) );
                }
                return morphTargets;
            }

            /** @brief 부품을 검사하고 스킨 유무 · 본 배치 · 역 바인드가 같은지 봅니다 — 합친 메시는 팔레트가 한 벌이라 바인드가 다른 부품을 함께 그릴 수 없다. 아니면 그 까닭입니다. */
            [[nodiscard]] static expected<void> validateMergeParts( vector_reference<const MeshMergePart> parts )
            {
                for ( const MeshMergePart& part : parts )
                {
                    expected<void> checked = validateMergePart( part );
                    if ( checked.has_value() == false )
                        return checked;
                }
                const Mesh& first    = *parts[0]._pMesh;
                const bool  bSkinned = first.hasSkin();
                for ( const MeshMergePart& part : parts )
                {
                    if ( part._socketBone.has_value() )
                    {
                        // 강체 부품은 첫 부품이 준 뼈대의 본 하나를 따른다. 제 스킨이 있으면 그 가중치를 말없이 버리게 되므로 받지 않는다.
                        const bool bRigid = bSkinned && part._pMesh->hasSkin() == false;
                        if ( bRigid == false || *part._socketBone >= first.getSkinBoneCount() )
                            return unexpected( Error{ ErrorType::InvalidArgument, "a socket part needs a skinned first part, no skin of its own and a socket bone of the first part's skeleton", part._name.c_str() } );
                        continue;
                    }
                    const bool bMixedSkin = part._pMesh->hasSkin() != bSkinned || ( bSkinned && part._pMesh->getSkinBinding().hasSameLayout( first.getSkinBinding() ) == false );
                    if ( bMixedSkin )
                        return unexpected( Error{ ErrorType::InvalidArgument, "a merge part differs from the first part in skin or bone layout - parts merge within one skeleton only", part._name.c_str() } );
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
            static void transformMorphDelta( const float4x4& matrix, MeshMorphDelta& inoutDelta )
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
             * @brief 부품을 조각으로 펴고 조각마다 머티리얼 그룹을 정합니다. 그룹(구간)은 처음 나온 순서이고 @p outGroups 은 그룹마다 처음 나온 조각입니다.
             * @return 고른 구간이 메시에 없거나, 그룹이 비거나, 한 그룹에 시점 가시성이 섞이면 그 까닭입니다.
             */
            [[nodiscard]] static expected<void> collectMergePieces( vector_reference<const MeshMergePart> parts, const IMeshMergeHook* pHooks, vector<MergePiece>& outPieces,
                                                                    vector<MergePiece>& outGroups )
            {
                outPieces.clear();
                outGroups.clear();
                for ( size_t partIndex = 0; partIndex < parts.size(); ++partIndex )
                {
                    const MeshMergePart& part = parts[partIndex];
                    MergePiece           piece;
                    piece._partIndex = static_cast<uint32>( partIndex );
                    if ( part._sections.empty() )
                    {
                        piece._source._name     = part._name;
                        piece._source._material = part._material;
                        piece._indexCount       = part._pMesh->getIndexCount();
                        outPieces.push_back( piece );
                    }
                    for ( const MeshMergeSectionSelection& pick : part._sections )
                    {
                        const optional<uint32> sectionIndex = part._pMesh->findSectionIndex( pick._source );
                        if ( sectionIndex.has_value() == false )
                            return unexpected( Error{ ErrorType::NotFound, "a merge part has no section of that name", part._name.c_str() }.appendDetail( "." ).appendDetail( pick._source.c_str() ) );
                        const MeshSection& section = part._pMesh->getSections()[*sectionIndex];
                        piece._source._name        = pick._name;
                        piece._source._material    = pick._material;
                        piece._firstIndex          = section._firstIndex;
                        piece._indexCount          = section._indexCount;
                        piece._visibility          = section._personVisibility;
                        outPieces.push_back( piece );
                    }
                }
                for ( MergePiece& piece : outPieces )
                {
                    piece._group = pHooks != nullptr ? pHooks->getMaterialGroup( piece._source ) : piece._source._name;
                    if ( piece._group.empty() )
                        return unexpected( Error{ ErrorType::InvalidArgument, "a merge piece got an empty material group", piece._source._name.c_str() } );
                    const MergePiece* pKnown = VectorUtil::findBy<&MergePiece::_group>( outGroups, piece._group );
                    if ( pKnown == nullptr )
                    {
                        outGroups.push_back( piece );
                    }
                    else if ( pHooks == nullptr )
                    {
                        // 훅이 없으면 조각 이름이 구간 이름이다 — 겹치면 다른 머티리얼의 조각이 한 구간에 섞인다.
                        return unexpected( Error{ ErrorType::AlreadyExists, "a merge piece name is used twice", piece._group.c_str() } );
                    }
                    else if ( pKnown->_visibility != piece._visibility )
                    {
                        // 구간 하나는 가시성 하나다 — 1 인칭에서 숨는 조각과 아닌 조각을 한 구간에 넣으면 어느 쪽인지 모른다.
                        return unexpected( Error{ ErrorType::InvalidArgument, "a merge group mixes person visibility", piece._group.c_str() } );
                    }
                }
                return {};
            }

            /**
             * @brief 조각이 쓰는 정점만 처음 쓰인 순서로 이어 붙이고(훅이 있으면 UV 를 옮긴다) 인덱스를 새 번호로 옮깁니다. 고르지 않은 구간의 정점은 빠진다.
             * @param outNewIndices 부품 정점 번호 → 합친 정점 번호(조각이 쓰지 않은 정점은 무효)입니다. 스킨 · 모프가 이것으로 따라 옮긴다.
             */
            static void appendPieceGeometry( const MergePiece& piece, const Mesh& mesh, const IMeshMergeHook* pHooks, vector<MeshVertex>& inoutVertices, vector<uint32>& inoutIndices,
                                             vector<uint32>& outNewIndices )
            {
                outNewIndices.assign( mesh.getVertexCount(), constant::invalid_index::kUint32 );
                const vector<uint32>&     indices  = mesh.getIndices();
                const vector<MeshVertex>& vertices = mesh.getCPUView().getVertices();
                for ( uint32 corner = piece._firstIndex; corner < piece._firstIndex + piece._indexCount; ++corner )
                {
                    const uint32 index = indices[corner];
                    if ( outNewIndices[index] == constant::invalid_index::kUint32 )
                    {
                        outNewIndices[index] = static_cast<uint32>( inoutVertices.size() );
                        MeshVertex vertex    = vertices[index];
                        if ( pHooks != nullptr )
                            vertex.setUV( pHooks->remapUV( piece._source, vertex.getUV() ) );
                        inoutVertices.push_back( vertex );
                    }
                    inoutIndices.push_back( outNewIndices[index] );
                }
            }

            /**
             * @brief 모프 타깃을 이름으로 합칩니다 — 없는 부품은 0 이라 조각이 가져온 정점의 차이만 옮겨 담는다.
             * @param pRestTransform 강체 부품이면 정점을 옮긴 쉬는 변환입니다(차이도 같이 돌린다). 아니면 nullptr 입니다.
             */
            static void mergeMorphTargets( const Mesh& mesh, const vector<uint32>& newIndices, const float4x4* pRestTransform, vector<MeshMorphTarget>& inoutTargets )
            {
                for ( const MeshMorphTarget& target : mesh.getMorphTargets() )
                {
                    MeshMorphTarget* pMerged = VectorUtil::findBy<&MeshMorphTarget::_name>( inoutTargets, target._name );
                    if ( pMerged == nullptr )
                    {
                        MeshMorphTarget created;
                        created._name = target._name;
                        inoutTargets.push_back( std::move( created ) );
                        pMerged = &inoutTargets.back();
                    }
                    for ( MeshMorphDelta delta : target._deltas )
                    {
                        if ( delta._vertexIndex >= newIndices.size() || newIndices[delta._vertexIndex] == constant::invalid_index::kUint32 )
                            continue;
                        delta._vertexIndex = newIndices[delta._vertexIndex];
                        if ( pRestTransform != nullptr )
                            transformMorphDelta( *pRestTransform, delta );
                        pMerged->_deltas.push_back( delta );
                    }
                }
            }

            /**
             * @brief `makeWeldedGeometry` 의 몸입니다. @p pOnlyWeighted 가 있으면 그 가중치가 0 이 아닌 이름의 모프 타깃만 펴고, 없으면 모든 타깃을 폅니다.
             * @details 타깃 하나는 형상 정점 수만큼 위치 · 노멀 델타를 편 배열이다. 몸처럼 타깃이 많은 메시에서 걸지 않을 타깃까지 펴면 그것이 용접 비용의 대부분이다.
             */
            static void weldMesh( const Mesh& mesh, const vector_reference<const BodyMorphWeight>* pOnlyWeighted, AppearanceGeometry& outGeometry )
            {
                outGeometry.clear();
                const vector<MeshVertex>&     vertices = mesh.getCPUView().getVertices();
                const vector<MeshSkinVertex>& skins    = mesh.getSkinVertices();
                const bool                    bSkinned = mesh.hasSkin();
                // 메시 정점마다 형상 정점 — 위치가 같은 정점(UV · 노멀 이음매)은 한 형상 정점이다. 노멀 · UV · 스킨은 그 위치의 첫 정점 것이다.
                // 용접기는 대표 점 번호를 처음 본 순서로 매기므로 새 번호는 곧 다음 형상 정점 번호다.
                PositionWelder welder;
                vector<uint32> vertexToWelded( vertices.size() );
                for ( size_t vertexIndex = 0; vertexIndex < vertices.size(); ++vertexIndex )
                {
                    const MeshVertex& vertex    = vertices[vertexIndex];
                    const uint32      welded    = welder.weld( vertex.getPosition() );
                    vertexToWelded[vertexIndex] = welded;
                    if ( welded < outGeometry.getVertexCount() )
                        continue;
                    outGeometry._positions.push_back( vertex.getPosition() );
                    outGeometry._normals.push_back( vertex.getNormal() );
                    outGeometry._uvs.push_back( vertex.getUV() );
                    if ( bSkinned )
                        outGeometry._skins.push_back( CharacterMeshUtilInternal::toSkinInfluence( skins[vertexIndex] ) );
                }
                // 삼각형은 메시의 삼각형 순서 그대로다(삼각형 i 가 메시의 삼각형 i — 피팅 가시성 · 절단이 그 번호로 읽는다).
                outGeometry._indices.reserve( mesh.getIndexCount() );
                for ( const uint32 index : mesh.getIndices() )
                {
                    outGeometry._indices.push_back( vertexToWelded[index] );
                }
                // 모프 타깃 — 메시는 움직이는 정점만 담는다(희소). 형상 정점마다 첫 모서리의 델타를 쓴다.
                const uint32  weldedCount = outGeometry.getVertexCount();
                vector<uint8> writtenList;
                outGeometry._morphs.reserve( mesh.getMorphTargetCount() );
                for ( const MeshMorphTarget& target : mesh.getMorphTargets() )
                {
                    if ( pOnlyWeighted != nullptr && isBaked( target._name, *pOnlyWeighted ) == false )
                        continue;
                    GeometryMorphTarget morph;
                    morph._name = target._name;
                    morph._positionDeltas.assign( weldedCount, float3{} );
                    morph._normalDeltas.assign( weldedCount, float3{} );
                    writtenList.assign( weldedCount, SW_FALSE );
                    for ( const MeshMorphDelta& delta : target._deltas )
                    {
                        if ( delta._vertexIndex >= vertexToWelded.size() )
                            continue;
                        const uint32 welded = vertexToWelded[delta._vertexIndex];
                        if ( writtenList[welded] == SW_TRUE )
                            continue;
                        writtenList[welded]           = SW_TRUE;
                        morph._positionDeltas[welded] = delta._position;
                        morph._normalDeltas[welded]   = delta._normal;
                    }
                    outGeometry._morphs.push_back( std::move( morph ) );
                }
            }

            /** @brief 메시 정점의 본 영향을 형상의 스킨 가중치로 옮깁니다(슬롯 그대로). */
            static SkinInfluence toSkinInfluence( const MeshSkinVertex& skin )
            {
                SkinInfluence influence;
                for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
                {
                    influence._joints[slot]  = skin._joints[slot];
                    influence._weights[slot] = skin._weights[slot];
                }
                return influence;
            }
        };
    } // namespace

    MeshSkinVertex CharacterMeshUtil::toMeshSkin( const SkinInfluence& influence )
    {
        MeshSkinVertex skin;
        for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
        {
            skin._joints[slot]  = influence._joints[slot];
            skin._weights[slot] = influence._weights[slot];
        }
        return skin;
    }

    void CharacterMeshUtil::makeWeldedGeometry( const Mesh& mesh, AppearanceGeometry& outGeometry )
    {
        CharacterMeshUtilInternal::weldMesh( mesh, nullptr, outGeometry );
    }

    void CharacterMeshUtil::makeMorphedWeldedGeometry( const Mesh& mesh, vector_reference<const BodyMorphWeight> morphWeights, AppearanceGeometry& outGeometry )
    {
        CharacterMeshUtilInternal::weldMesh( mesh, &morphWeights, outGeometry );
        outGeometry.applyMorphs( morphWeights );
    }

    shared_ptr<Mesh> CharacterMeshUtil::createBakedMesh( const Mesh& source, vector_reference<const BodyMorphWeight> morphWeights, const AppearanceGeometry* pWelded,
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

        vector<float3> positionOffsets( vertexCount, float3{} );
        vector<float3> normalOffsets( vertexCount, float3{} );
        Internal::accumulateMorphOffsets( source, morphWeights, positionOffsets, normalOffsets );

        vector<uint32>         newIndices;
        vector<uint8>          triangleKeptList;
        vector<MeshVertex>     bakedList;
        vector<uint32>         bakedIndices;
        vector<MeshSkinVertex> bakedSkins;
        Internal::bakeVertices( source, positionOffsets, normalOffsets, pWelded, pFit, bakedList, bakedSkins, bakedIndices, newIndices, triangleKeptList );
        vector<MeshSection>     sections     = Internal::remapSections( source, triangleKeptList );
        vector<MeshMorphTarget> morphTargets = Internal::remapKeptMorphTargets( source, morphWeights, newIndices );

        shared_ptr<Mesh> baked = Mesh::create( MeshCPUAccess::Keep );
        // 위치가 바뀌었으므로 탄젠트를 다시 구한다. 번호는 남은 정점 안이다(위에서 만들었다).
        (void)baked->setGeometry( std::move( bakedList ), std::move( bakedIndices ) );
        const bool bSkin = source.hasSkin() == false || baked->setSkin( std::move( bakedSkins ), source.getSkinBinding() );
        if ( bSkin == false )
            return nullptr; // 메시가 까닭을 남겼다
        if ( baked->setMorphTargets( std::move( morphTargets ) ) == false || baked->setSections( std::move( sections ) ) == false )
            return nullptr;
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
        (void)bodySurface.addSurface( 0, bodyGeometry._positions, bodyGeometry._indices );
        bodySurface.build();

        // 장비는 모서리마다 한 점 — 같은 자리의 모서리는 같은 몸 위치에 묶이므로 이음매가 벌어지지 않는다.
        AppearanceGeometry garment;
        garment._positions.reserve( garmentVertexCount );
        for ( const MeshVertex& vertex : inoutGarment.getCPUView().getVertices() )
        {
            garment._positions.push_back( vertex.getPosition() );
        }
        vector<SurfaceBinding> bindings;
        SurfaceBinding::bindPoints( bodyGeometry, bodySurface, garment._positions, maxDistance, bindings );
        SurfaceBinding::transferMorphs( bodyGeometry, bindings, garment );
        SurfaceBinding::transferSkinWeights( bodyGeometry, bindings, garment );

        const uint32 unboundCount = static_cast<uint32>(
            ContainerUtil::countIf( bindings, []( const SurfaceBinding& binding )
        { return binding._bBound == SW_FALSE; } ) );
        // 묶이지 않은 정점은 장비의 원래 스킨(없으면 첫 본)을 지킨다 — 가중치 0 으로 두면 스키닝이 원점으로 접는다. 그 수는 부르는 쪽이 오류로 알린다.
        vector<MeshSkinVertex> skins = inoutGarment.hasSkin() ? inoutGarment.getSkinVertices() : vector<MeshSkinVertex>( garmentVertexCount );
        for ( uint32 vertex = 0; vertex < garmentVertexCount && vertex < garment._skins.size(); ++vertex )
        {
            if ( bindings[vertex]._bBound == SW_TRUE )
                skins[vertex] = CharacterMeshUtil::toMeshSkin( garment._skins[vertex] );
        }
        // 모프 — 장비에만 있는 타깃은 그대로, 몸에서 온 이름은 옮긴 것으로(움직이는 정점만 담는다).
        vector<MeshMorphTarget> targets;
        for ( const MeshMorphTarget& target : inoutGarment.getMorphTargets() )
        {
            if ( garment.findMorph( target._name ) == nullptr )
                targets.push_back( target );
        }
        for ( const GeometryMorphTarget& morph : garment._morphs )
        {
            MeshMorphTarget target;
            target._name = morph._name;
            for ( uint32 vertex = 0; vertex < garmentVertexCount && vertex < morph._positionDeltas.size(); ++vertex )
            {
                const float3 normalDelta = vertex < morph._normalDeltas.size() ? morph._normalDeltas[vertex] : float3{};
                const bool   bMoves      = morph._positionDeltas[vertex].getLengthSquared() > 0.0f || normalDelta.getLengthSquared() > 0.0f;
                if ( bMoves )
                    target._deltas.push_back( MeshMorphDelta{ vertex, morph._positionDeltas[vertex], normalDelta } );
            }
            targets.push_back( std::move( target ) );
        }
        // 옷의 원래 뼈 번호가 몸 본 수 밖이면 스킨이 거절된다. 그때는 모든 정점을 묶지 못한 것으로 알린다(setSkin 이 까닭을 남겼다).
        if ( inoutGarment.setSkin( std::move( skins ), body.getSkinBinding() ) == false || inoutGarment.setMorphTargets( std::move( targets ) ) == false )
            return garmentVertexCount;
        return unboundCount;
    }

    expected<MeshMergeResult> CharacterMeshUtil::mergeMeshes( vector_reference<const MeshMergePart> parts, const IMeshMergeHook* pHooks )
    {
        using Internal = CharacterMeshUtilInternal;
        if ( parts.empty() )
            return unexpected( Error{ ErrorType::InvalidArgument, "nothing to merge" } );

        // 부품을 검사하고 스킨 유무 · 본 배치 · 역 바인드가 같은지 본다 — 섞이면 한 메시로 스키닝할 수 없다.
        const expected<void> valid = Internal::validateMergeParts( parts );
        if ( valid.has_value() == false )
            return unexpected( valid.error() );
        const Mesh& first    = *parts[0]._pMesh;
        const bool  bSkinned = first.hasSkin();

        // 그룹(구간)은 처음 나온 순서이고, 같은 그룹의 조각은 입력 순서로 이어 붙는다.
        vector<Internal::MergePiece> pieces;
        vector<Internal::MergePiece> groups;
        const expected<void>         collected = Internal::collectMergePieces( parts, pHooks, pieces, groups );
        if ( collected.has_value() == false )
            return unexpected( collected.error() );

        vector<MeshVertex>      vertices;
        vector<uint32>          indices;
        vector<MeshSkinVertex>  skins;
        vector<MeshMorphTarget> targets;
        vector<MeshSection>     sections;
        vector<uint32>          newIndices;
        bool                    bAnyGPUMorph = false;
        MeshMergeResult         result;
        result._parts.reserve( parts.size() );
        for ( const MeshMergePart& part : parts )
        {
            result._parts.push_back( MeshMergePartRange{ part._name, part._socketBone, part._restTransform, {} } );
        }
        for ( const Internal::MergePiece& group : groups )
        {
            MeshSection section;
            section._name             = group._group;
            section._firstIndex       = static_cast<uint32>( indices.size() );
            section._personVisibility = group._visibility;
            for ( const Internal::MergePiece& piece : pieces )
            {
                if ( piece._group != group._group )
                    continue;
                const MeshMergePart& part        = parts[piece._partIndex];
                const Mesh&          mesh        = *part._pMesh;
                const uint32         firstVertex = static_cast<uint32>( vertices.size() );
                const uint32         firstIndex  = static_cast<uint32>( indices.size() );
                bAnyGPUMorph                     = bAnyGPUMorph || mesh.isGPUMorphEnabled();
                Internal::appendPieceGeometry( piece, mesh, pHooks, vertices, indices, newIndices );
                result._parts[piece._partIndex]._ranges.push_back( MeshMergeRange{ firstVertex, static_cast<uint32>( vertices.size() ) - firstVertex, firstIndex,
                                                                                   static_cast<uint32>( indices.size() ) - firstIndex } );
                const bool bRigid = part._socketBone.has_value();
                if ( bRigid )
                {
                    // 쉬는 자리로 옮기고 소켓 본 하나에 가중치 1 로 묶는다. 바인드 자세에서 그 자리에 있고 본을 따라 강체로 움직인다.
                    MeshSkinVertex rigid;
                    rigid._joints[0] = static_cast<uint16>( *part._socketBone );
                    skins.resize( vertices.size(), rigid );
                    for ( size_t vertex = firstVertex; vertex < vertices.size(); ++vertex )
                    {
                        Internal::transformVertex( part._restTransform, vertices[vertex] );
                    }
                }
                else if ( bSkinned )
                {
                    // 합친 메시의 역 바인드는 첫 부품의 것 하나다 — 쓰는 본의 바인드 자세가 다른 부품은 그 자세로 옮긴다.
                    const bool                 bRebind = mesh.getSkinBinding().matchesForVertices( first.getSkinBinding(), mesh.getSkinVertices() ) == false;
                    expected<vector<float4x4>> rebinds = bRebind ? mesh.getSkinBinding().makeRebindMatrices( first.getSkinBinding() ) : expected<vector<float4x4>>{ vector<float4x4>{} };
                    if ( rebinds.has_value() == false )
                        return unexpected( rebinds.error() );
                    skins.resize( vertices.size() );
                    for ( size_t vertex = 0; vertex < newIndices.size(); ++vertex )
                    {
                        const uint32 newIndex = newIndices[vertex];
                        if ( newIndex == constant::invalid_index::kUint32 )
                            continue;
                        skins[newIndex] = mesh.getSkinVertices()[vertex];
                        if ( bRebind )
                            MeshSkinBinding::skinVertex( *rebinds, skins[newIndex], vertices[newIndex] );
                    }
                }
                Internal::mergeMorphTargets( mesh, newIndices, bRigid ? &part._restTransform : nullptr, targets );
            }
            section._indexCount = static_cast<uint32>( indices.size() ) - section._firstIndex;
            sections.push_back( section );
        }
        if ( indices.empty() )
            return unexpected( Error{ ErrorType::InvalidArgument, "every merge part is empty - there is nothing to draw" } );

        shared_ptr<Mesh> merged = Mesh::create( MeshCPUAccess::Keep );
        // 조각마다 검사된 번호를 합친 정점 번호로 옮겼다 — 합친 정점 안이다.
        if ( pHooks != nullptr )
            (void)merged->setGeometry( std::move( vertices ), std::move( indices ) ); // UV 를 옮겼을 수 있으므로 탄젠트를 다시 구한다
        else
            (void)merged->setGeometryWithTangents( std::move( vertices ), std::move( indices ) );
        if ( bSkinned && merged->setSkin( std::move( skins ), first.getSkinBinding() ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the merged skin was refused (see the log above)" } );
        if ( merged->setMorphTargets( std::move( targets ) ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the merged morph targets were refused (see the log above)" } );
        if ( merged->setSections( std::move( sections ) ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the merged sections were refused (see the log above)" } );
        merged->setGPUMorphEnabled( bAnyGPUMorph );

        result._mesh = std::move( merged );
        return result;
    }

    expected<shared_ptr<Mesh>> MeshMergeResult::extractPart( const hashed_string& partName ) const
    {
        using Internal                  = CharacterMeshUtilInternal;
        const MeshMergePartRange* pPart = VectorUtil::findBy<&MeshMergePartRange::_name>( _parts, partName );
        if ( _mesh == nullptr || pPart == nullptr )
            return unexpected( Error{ ErrorType::NotFound, "the merged mesh has no part of that name", partName.c_str() } );

        const bool                bRigid      = pPart->_socketBone.has_value();
        const bool                bKeepSkin   = bRigid == false && _mesh->hasSkin();
        const float4x4            inverseRest = pPart->_restTransform.inverse();
        const vector<MeshVertex>& sources     = _mesh->getCPUView().getVertices();
        vector<MeshVertex>        vertices;
        vector<uint32>            indices;
        vector<MeshSkinVertex>    skins;
        vector<uint32>            newIndices( _mesh->getVertexCount(), constant::invalid_index::kUint32 );
        for ( const MeshMergeRange& range : pPart->_ranges )
        {
            for ( uint32 vertex = range._firstVertex; vertex < range._firstVertex + range._vertexCount; ++vertex )
            {
                newIndices[vertex] = static_cast<uint32>( vertices.size() );
                vertices.push_back( sources[vertex] );
                if ( bRigid )
                    Internal::transformVertex( inverseRest, vertices.back() );
                if ( bKeepSkin )
                    skins.push_back( _mesh->getSkinVertices()[vertex] );
            }
            for ( uint32 corner = range._firstIndex; corner < range._firstIndex + range._indexCount; ++corner )
            {
                indices.push_back( newIndices[_mesh->getIndices()[corner]] ); // 조각의 인덱스는 그 조각의 정점 범위 안이다(`MeshMergeRange`)
            }
        }
        if ( indices.empty() )
            return unexpected( Error{ ErrorType::NotFound, "the part has no triangles in the merged mesh", partName.c_str() } );

        vector<MeshMorphTarget> targets = Internal::remapKeptMorphTargets( *_mesh, vector_reference<const BodyMorphWeight>{}, newIndices );
        for ( MeshMorphTarget& target : targets )
        {
            for ( MeshMorphDelta& delta : target._deltas )
            {
                if ( bRigid )
                    Internal::transformMorphDelta( inverseRest, delta );
            }
        }

        shared_ptr<Mesh> part = Mesh::create( MeshCPUAccess::Keep );
        (void)part->setGeometryWithTangents( std::move( vertices ), std::move( indices ) ); // 번호는 방금 옮긴 정점 안이다
        const bool bSkin = bKeepSkin == false || part->setSkin( std::move( skins ), _mesh->getSkinBinding() );
        if ( bSkin == false || part->setMorphTargets( std::move( targets ) ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the extracted part was refused (see the log above)", partName.c_str() } );
        part->setGPUMorphEnabled( _mesh->isGPUMorphEnabled() );
        return part;
    }
} // namespace sw
