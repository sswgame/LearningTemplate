#include "pch.h"

#include "Engine/Animation/Scene/MeshVertexAnimationBaker.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertexAnimation.h"

namespace sw
{
    namespace
    {
        /** @brief 팔레트로 메시 정점을 스키닝합니다(mesh_skin.hlsl 과 같은 식). 위치 · 노멀을 정점 순서로 냅니다. 관절 번호는 팔레트 안이어야 한다(`bake` 가 먼저 본다). */
        void skinVertices( const Mesh& skinMesh, const vector<float4x4>& listPalette, vector<float3>& outListPosition, vector<float3>& outListNormal )
        {
            const vector<MeshVertex>&     listVertex = skinMesh.getCPUView().getVertices();
            const vector<MeshSkinVertex>& listSkin   = skinMesh.getSkinVertices();
            outListPosition.resize( listVertex.size() );
            outListNormal.resize( listVertex.size() );
            const uint32 boneCount = static_cast<uint32>( listPalette.size() );
            for ( size_t vertexIndex = 0; vertexIndex < listVertex.size(); ++vertexIndex )
            {
                const MeshVertex& vertex   = listVertex[vertexIndex];
                const float3      position = vertex.getPosition();
                const float3      normal   = vertex.getNormal();
                if ( vertexIndex >= listSkin.size() || boneCount == 0 )
                {
                    outListPosition[vertexIndex] = position;
                    outListNormal[vertexIndex]   = normal;
                    continue;
                }
                // mesh_skin.hlsl 과 같은 식 — 본 넷을 가중치로 섞고, 노멀은 이동 없이 옮겨 정규화한다.
                float3 skinnedPosition{};
                float3 skinnedNormal{};
                for ( uint32 influence = 0; influence < MeshSkinVertex::kMaxInfluence; ++influence )
                {
                    const uint32    bone   = static_cast<uint32>( listSkin[vertexIndex]._arrJoint[influence] );
                    const float32   weight = listSkin[vertexIndex]._arrWeight[influence];
                    const float4x4& matrix = listPalette[bone];
                    skinnedPosition        = skinnedPosition + float3::transform( position, matrix ) * weight;
                    skinnedNormal          = skinnedNormal + float3::transformVector( normal, matrix ) * weight;
                }
                const float32 normalLength   = skinnedNormal.getLength();
                outListPosition[vertexIndex] = skinnedPosition;
                outListNormal[vertexIndex]   = normalLength > MathUtil::kEpsilon ? skinnedNormal * ( 1.0f / normalLength ) : normal;
            }
        }
    } // namespace

    bool MeshVertexAnimationBaker::bake( const Mesh& skinMesh, const Skeleton& skeleton, const AnimationClip& clip, float32 framesPerSecond, bool bAnchorRootMotion,
                                         MeshVertexAnimation& outAnimation )
    {
        outAnimation           = MeshVertexAnimation{};
        const bool bCannotBake = skinMesh.hasSkin() == false || skeleton.canDrawSkinBinding( skinMesh.getSkinBinding() ) == false || framesPerSecond <= 0.0f;
        if ( bCannotBake )
        {
            SW_LOG_WARNING_ID( "MeshVertexAnimationBaker.VertexAnimationBakeSkipped", "Vertex animation bake skipped: the mesh has no skin or does not fit the skeleton (mesh bones %#, skeleton bones %#)", skinMesh.getSkinBoneCount(),
                               skeleton.getBoneCount() );
            return false;
        }
        const float32 duration    = clip.getPlayLength();
        const bool    bLoop       = clip.getDefaultLoopMode() == LoopMode::Loop;
        const uint32  vertexCount = skinMesh.getVertexCount();
        // 프레임 수는 정수로 바꾸기 전에 실수로 잰다 — 긴 클립이면 uint32 를 넘어 변환이 UB 다.
        const float32 frameSpan = duration * framesPerSecond;
        if ( static_cast<float64>( frameSpan + 1.0f ) * vertexCount > static_cast<float64>( kMaxSampleCount ) )
        {
            SW_LOG_ERROR_ID( "MeshVertexAnimationBaker.VertexAnimationTooLarge", "Vertex animation bake of clip '%#' refused: %# frames x %# vertices is over %# samples", clip.getName().c_str(), frameSpan,
                             vertexCount, kMaxSampleCount );
            return false;
        }
        // 반복 클립의 끝 프레임은 첫 프레임과 같아 싣지 않는다(셰이더가 감아 보간한다). 반복하지 않으면 끝 시각을 마지막 프레임으로 싣는다.
        const uint32 frameCount = bLoop ? MathUtil::max( MathUtil::roundToInt<uint32>( frameSpan ), 1u ) : MathUtil::roundToIntClamped<uint32>( MathUtil::floor( frameSpan ) ) + 1u;
        // 셰이더 스키닝도 관절 번호를 바인드 안이라 믿는다. 밖이면 다른 본으로 조용히 붙이지 않고 표를 굽지 않는다.
        const size_t                  bindBoneCount = skinMesh.getSkinBinding()._listInverseBind.size();
        const vector<MeshSkinVertex>& listSkin      = skinMesh.getSkinVertices();
        for ( const MeshSkinVertex& skin : listSkin )
        {
            for ( const uint16 joint : skin._arrJoint )
            {
                if ( static_cast<size_t>( joint ) >= bindBoneCount )
                {
                    SW_LOG_ERROR_ID( "MeshVertexAnimationBaker.JointOutsideBinding", "Vertex animation bake of clip '%#' refused: joint %# is outside the %# bound bones", clip.getName().c_str(),
                                     static_cast<uint32>( joint ), static_cast<uint32>( bindBoneCount ) );
                    return false;
                }
            }
        }
        // 반복 클립은 표 한 바퀴가 클립 길이와 꼭 같아야 CPU 시각과 어긋나지 않는다 — 프레임율을 프레임 수 / 길이로 맞춘다.
        const float32 effectiveRate = ( bLoop && duration > 0.0f ) ? static_cast<float32>( frameCount ) / duration : framesPerSecond;

        vector<optional<uint32>> listTrackToBone;
        if ( clip.tryMakeTrackToBoneMap( skeleton, listTrackToBone ) == false )
            return false; // 틀린 스켈레톤으로 표를 굽지 않는다 — 까닭은 함수가 남겼다
        Pose             pose;
        Pose             scratchTrackPose;
        vector<float4x4> listModel;
        vector<float4x4> listPalette;
        vector<float3>   listPosition;
        vector<float3>   listNormal;
        // 위치 경계는 모든 프레임을 봐야 나오므로 float 로 다 모은 뒤 한 번에 압축한다(`MeshVertexAnimation::quantize`).
        vector<float3> listAllPosition;
        vector<float3> listAllNormal;
        listAllPosition.reserve( static_cast<size_t>( frameCount ) * vertexCount );
        listAllNormal.reserve( static_cast<size_t>( frameCount ) * vertexCount );
        for ( uint32 frameIndex = 0; frameIndex < frameCount; ++frameIndex )
        {
            const float32 time = MathUtil::min( static_cast<float32>( frameIndex ) / effectiveRate, duration );
            pose.setToReference( skeleton );
            if ( clip.samplePose( skeleton, time, listTrackToBone, pose, scratchTrackPose, bAnchorRootMotion ) == false )
                return false;
            pose.computeModelSpace( skeleton.getParentIndices(), listModel );
            Pose::computeSkinPalette( skinMesh.getSkinBinding()._listInverseBind, listModel, listPalette );
            skinVertices( skinMesh, listPalette, listPosition, listNormal );
            listAllPosition.insert( listAllPosition.end(), listPosition.begin(), listPosition.end() );
            listAllNormal.insert( listAllNormal.end(), listNormal.begin(), listNormal.end() );
        }
        outAnimation._frameCount  = frameCount;
        outAnimation._vertexCount = vertexCount;
        if ( outAnimation.quantize( listAllPosition, listAllNormal ) == false )
        {
            outAnimation = MeshVertexAnimation{};
            return false;
        }
        outAnimation._framesPerSecond   = effectiveRate;
        outAnimation._duration          = clip.getDuration();
        outAnimation._loopMode          = bLoop ? LoopMode::Loop : LoopMode::Once;
        outAnimation._bAnchorRootMotion = bAnchorRootMotion ? SW_TRUE : SW_FALSE;
        return true;
    }
} // namespace sw
