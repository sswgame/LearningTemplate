#include "pch.h"

#include "Editor/Base/Asset/ModelImport/BodySurfaceTransfer.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/CharacterMeshUtil.h"
#include "Engine/World/Character/Fit/SurfaceBVH.h"
#include "Engine/World/Character/Fit/SurfaceBinding.h"

namespace sw::editor
{
    namespace
    {
        /** @struct BodySurfaceTransferInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct BodySurfaceTransferInternal
        {
            static constexpr uint32 kMaxBlendedJoint = MeshSkinVertex::kMaxInfluence * 3;

            /** @brief 원본의 모프 대상을 장비로 옮깁니다(같은 이름은 바꿈). 묶이지 않은 정점의 델타는 0 입니다. @p listBinding 은 @p inoutTarget 의 정점마다 하나입니다. */
            static void transferMorphs( const AppearanceGeometry& source, vector_reference<const SurfaceBinding> listBinding, AppearanceGeometry& inoutTarget )
            {
                const uint32 targetVertexCount = inoutTarget.getVertexCount();
                for ( const AppearanceGeometry::MorphTarget& sourceMorph : source._listMorph )
                {
                    AppearanceGeometry::MorphTarget transferred;
                    transferred._name = sourceMorph._name;
                    transferred._listPositionDelta.assign( targetVertexCount, float3::Zero );
                    const bool bHasNormalDelta = sourceMorph._listNormalDelta.size() == source._listPosition.size();
                    if ( bHasNormalDelta )
                        transferred._listNormalDelta.assign( targetVertexCount, float3::Zero );
                    for ( uint32 vertex = 0; vertex < targetVertexCount && vertex < listBinding.size(); ++vertex )
                    {
                        const SurfaceBinding& binding = listBinding[vertex];
                        if ( binding._bBound == SW_FALSE )
                            continue;
                        const uint32 indexA                    = source.getCornerVertexIndex( binding._triangle, 0 );
                        const uint32 indexB                    = source.getCornerVertexIndex( binding._triangle, 1 );
                        const uint32 indexC                    = source.getCornerVertexIndex( binding._triangle, 2 );
                        transferred._listPositionDelta[vertex] = CharacterGeometryUtil::interpolateBarycentric(
                            sourceMorph._listPositionDelta[indexA], sourceMorph._listPositionDelta[indexB], sourceMorph._listPositionDelta[indexC], binding._baryU, binding._baryV );
                        if ( bHasNormalDelta )
                        {
                            transferred._listNormalDelta[vertex] = CharacterGeometryUtil::interpolateBarycentric(
                                sourceMorph._listNormalDelta[indexA], sourceMorph._listNormalDelta[indexB], sourceMorph._listNormalDelta[indexC], binding._baryU, binding._baryV );
                        }
                    }
                    AppearanceGeometry::MorphTarget* pExisting = VectorUtil::findBy<&AppearanceGeometry::MorphTarget::_name>( inoutTarget._listMorph, transferred._name );
                    if ( pExisting != nullptr )
                        *pExisting = std::move( transferred );
                    else
                        inoutTarget._listMorph.push_back( std::move( transferred ) );
                }
            }

            /** @brief 원본의 스킨 가중치를 장비로 옮깁니다. 세 정점 가중치를 무게중심으로 섞어 큰 네 개를 남기고 합을 1 로 맞춥니다. */
            static void transferSkinWeights( const AppearanceGeometry& source, vector_reference<const SurfaceBinding> listBinding, AppearanceGeometry& inoutTarget )
            {
                if ( source.isSkinned() == false )
                    return;
                const uint32 targetVertexCount = inoutTarget.getVertexCount();
                inoutTarget._listSkin.resize( targetVertexCount, MeshSkinVertex::makeZeroWeight() );
                for ( uint32 vertex = 0; vertex < targetVertexCount && vertex < listBinding.size(); ++vertex )
                {
                    const SurfaceBinding& binding = listBinding[vertex];
                    if ( binding._bBound == SW_FALSE )
                        continue;
                    uint16        arrJoint[kMaxBlendedJoint]{};
                    float32       arrWeight[kMaxBlendedJoint]{};
                    uint32        jointCount         = 0;
                    const float32 arrCornerWeight[3] = { 1.0f - binding._baryU - binding._baryV, binding._baryU, binding._baryV };
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        const MeshSkinVertex& influence = source._listSkin[source.getCornerVertexIndex( binding._triangle, corner )];
                        for ( uint32 slot = 0; slot < MeshSkinVertex::kMaxInfluence; ++slot )
                        {
                            const float32 weight = influence._arrWeight[slot] * arrCornerWeight[corner];
                            if ( weight <= 0.0f )
                                continue;
                            uint32 found = jointCount;
                            for ( uint32 existing = 0; existing < jointCount; ++existing )
                            {
                                if ( arrJoint[existing] == influence._arrJoint[slot] )
                                {
                                    found = existing;
                                    break;
                                }
                            }
                            if ( found == jointCount )
                            {
                                arrJoint[jointCount]  = influence._arrJoint[slot];
                                arrWeight[jointCount] = 0.0f;
                                ++jointCount;
                            }
                            arrWeight[found] += weight;
                        }
                    }
                    // 큰 가중치 넷만 남긴다(선택 정렬이며 많아야 열둘이다).
                    MeshSkinVertex result = MeshSkinVertex::makeZeroWeight();
                    float32        total  = 0.0f;
                    for ( uint32 slot = 0; slot < MeshSkinVertex::kMaxInfluence; ++slot )
                    {
                        uint32  bestIndex  = jointCount;
                        float32 bestWeight = 0.0f;
                        for ( uint32 candidate = 0; candidate < jointCount; ++candidate )
                        {
                            if ( arrWeight[candidate] > bestWeight )
                            {
                                bestWeight = arrWeight[candidate];
                                bestIndex  = candidate;
                            }
                        }
                        if ( bestIndex == jointCount )
                            break;
                        result._arrJoint[slot]  = arrJoint[bestIndex];
                        result._arrWeight[slot] = bestWeight;
                        total += bestWeight;
                        arrWeight[bestIndex] = 0.0f;
                    }
                    if ( total > 0.0f )
                    {
                        for ( float32& weight : result._arrWeight )
                        {
                            weight /= total;
                        }
                    }
                    inoutTarget._listSkin[vertex] = result;
                }
            }
        };
    } // namespace

    uint32 BodySurfaceTransfer::transfer( const BakeStepKey<BodySurfaceTransfer>& /*key*/, const Mesh& body, Mesh& inoutGarment, float32 maxDistance )
    {
        const uint32 garmentVertexCount = inoutGarment.getVertexCount();
        if ( body.hasSkin() == false )
        {
            SW_LOG_ERROR_ID( "BodySurfaceTransfer.BodyNeedsSkin", "Body surface transfer needs a skinned body mesh - the garment is left as it is" );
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
        BodySurfaceTransferInternal::transferMorphs( bodyGeometry, listBinding, garment );
        BodySurfaceTransferInternal::transferSkinWeights( bodyGeometry, listBinding, garment );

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
} // namespace sw::editor
