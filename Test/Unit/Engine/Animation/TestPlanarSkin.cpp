// PlanarSkinTest — 2D 골격 메시(`PlanarSkinComponent`)가 짓는 본 사슬 · 스킨 가중치 · 앞면 · 흔들림 클립(nogpu).
#include "pch.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/PlanarSkinComponent.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/Component/PlanarSkinComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestPlanarSkin )

using namespace sw;

SW_TEST_CASE( PlanarSkinTest, MeshIsSkinnedToAVerticalChainAndFacesTheCamera )
{
    const shared_ptr<Skeleton> skeleton = PlanarSkinComponentTestAccess::makeSkeleton( 2.0f, 4u );
    const shared_ptr<Mesh>     mesh     = PlanarSkinComponentTestAccess::makeMesh( float2{ 1.0f, 2.0f }, 4u, 3u );
    SW_REQUIRE_TRUE( skeleton != nullptr && mesh != nullptr );
    SW_EXPECT_EQUAL( 4u, skeleton->getBoneCount() );
    SW_EXPECT_EQUAL( 4u, mesh->getSkinBoneCount() );
    SW_REQUIRE_TRUE( mesh->hasSkin() );
    for ( const MeshSkinVertex& skin : mesh->getSkinVertices() )
    {
        SW_EXPECT_NEAR( 1.0f, skin._weights[0] + skin._weights[1], 1.0e-5f );
        SW_EXPECT_TRUE( skin._joints[0] < 4u && skin._joints[1] < 4u );
    }
    const vector<MeshVertex>& vertices = mesh->getCPUView().getVertices();
    SW_REQUIRE_TRUE( vertices.size() >= 3 );
    const float3 first  = vertices[0].getPosition();
    const float3 facing = ( vertices[1].getPosition() - first ).cross( vertices[2].getPosition() - first );
    SW_EXPECT_TRUE( facing._z < 0.0f );

    SW_EXPECT_TRUE( PlanarSkinComponentTestAccess::makeMesh( float2{ 0.0f, 2.0f }, 4u, 3u ) == nullptr );
    SW_EXPECT_TRUE( PlanarSkinComponentTestAccess::makeSkeleton( 2.0f, 1u ) == nullptr );
}

SW_TEST_CASE( PlanarSkinTest, ClipBendsTheTipBothWays )
{
    const shared_ptr<Skeleton> skeleton = PlanarSkinComponentTestAccess::makeSkeleton( 2.0f, 4u );
    SW_REQUIRE_TRUE( skeleton != nullptr );
    const vector<PlanarSkinKey> keys = {
        {0.0f,   0.0f},
        {0.5f,  20.0f},
        {1.5f, -20.0f},
        {2.0f,   0.0f}
    };
    SW_EXPECT_NEAR( 10.0f, PlanarSkinComponentTestAccess::sampleSway( keys, 0.25f ), 1.0e-4f );
    SW_EXPECT_NEAR( 10.0f, PlanarSkinComponentTestAccess::sampleSway( keys, 2.25f ), 1.0e-4f );

    const shared_ptr<AnimationClip> clip = PlanarSkinComponentTestAccess::makeClip( *skeleton, keys, Duration::zero() );
    SW_REQUIRE_TRUE( clip != nullptr );
    SW_EXPECT_NEAR( 2.0f, clip->getPlayLength(), 1.0e-3f );
    vector<optional<uint32>> trackToBone;
    SW_REQUIRE_TRUE( clip->tryMakeTrackToBoneMap( *skeleton, trackToBone ) );

    const auto sampleTipX = [&]( float32 time )
    {
        Pose pose;
        Pose scratch;
        pose.setToReference( *skeleton );
        SW_EXPECT_TRUE( clip->samplePose( *skeleton, time, trackToBone, pose, scratch, false ) );
        vector<float4x4> models;
        pose.computeModelSpace( skeleton->getParentIndices(), models );
        return models.back().getTranslation()._x;
    };
    // +Z 축 회전은 위로 뻗은 사슬의 끝을 -X 로 눕힌다.
    SW_EXPECT_TRUE( sampleTipX( 0.5f ) < -0.2f );
    SW_EXPECT_TRUE( sampleTipX( 1.5f ) > 0.2f );
    SW_EXPECT_TRUE( PlanarSkinComponentTestAccess::makeClip( *skeleton, {}, Duration::zero() ) == nullptr );
}

SW_TEST_FILE_END()
