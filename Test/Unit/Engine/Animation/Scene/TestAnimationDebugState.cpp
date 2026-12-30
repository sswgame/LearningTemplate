// AnimationDebugStateTest — 진단 상태의 층(몸 부위)마다의 클립 · 가중치 · 섞임 진행(`SkeletalMeshComponent::collectDebugState`, 되감기 · 디버그 HUD 가 읽는다, nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/PlanarSkinComponent.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/Scene/AnimationDebugState.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Animation/Component/PlanarSkinComponentTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestAnimationDebugState )

using namespace sw;

/** @brief [AnimationDebugStateTest] 기본 층이 섞이는 중에 마스크 층 둘과 코드 레이어가 얹히면 층마다의 마스크 · 클립 · 가중치 · 섞임이 얹는 차례로 담긴다 */
SW_TEST_CASE( AnimationDebugStateTest, ReportsClipsAndWeightsPerMaskedLayer )
{
    const shared_ptr<Skeleton> skeleton = PlanarSkinComponentTestAccess::makeSkeleton( 2.0f, 5u );
    SW_REQUIRE_TRUE( skeleton != nullptr );
    const vector<PlanarSkinKey> listKey = {
        {0.0f,  0.0f},
        {2.0f, 20.0f}
    };

    const test::ScopedScratchDomain domain;
    static constexpr string_view    kGraph = "<AnimationGraphAsset entry=\"Walk\">"
                                             "<nodes><node id=\"1\" name=\"Walk\" loopMode=\"Loop\"/><node id=\"2\" name=\"Run\" loopMode=\"Loop\"/></nodes>"
                                             "<bone_masks><bone_mask name=\"UpperBody\"><roots><entry bone=\"Bone2\" weight=\"1\"/></roots></bone_mask>"
                                             "<bone_mask name=\"Head\"><roots><entry bone=\"Bone3\" weight=\"1\"/></roots></bone_mask></bone_masks>"
                                             "<layers><layer name=\"Arms\" clip=\"Aim\" mask=\"UpperBody\" weight=\"0.5\" blend=\"Override\"/>"
                                             "<layer name=\"Gaze\" clip=\"Look\" mask=\"Head\" weight=\"0.75\" blend=\"Override\"/></layers></AnimationGraphAsset>";
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "layers.animgraph.xml" ), string{ kGraph } ).has_value() );

    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Layered" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent*     pMesh     = pObject->addComponent<SkeletalMeshComponent>();
    SkeletalAnimatorComponent* pAnimator = pObject->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_TRUE( pMesh != nullptr && pAnimator != nullptr );
    pMesh->setSkeleton( skeleton );
    // 클립마다 따로 짓는다 — 같은 클립을 두 이름에 걸면 표 이름을 가를 수 없다.
    for ( const utf8* pName : { "Walk", "Run", "Aim", "Look", "Flinch" } )
    {
        pAnimator->setClip( hashed_string( pName ), PlanarSkinComponentTestAccess::makeClip( *skeleton, listKey, Duration::zero() ) );
    }
    test::ReflectedFieldRead::edit<AssetRef<AnimationGraphAsset>>( *pAnimator, "_animationGraphPath" ) = test::ScopedScratchDomain::makeID( "layers.animgraph.xml" ).str();
    manager.beginPlay();
    AnimationLayerDef flinch;
    flinch._clipName     = hashed_string( "Flinch" );
    flinch._maskRootBone = hashed_string( "Bone4" );
    flinch._weight       = 0.25f;
    SW_REQUIRE_TRUE( pAnimator->addLayer( flinch ).has_value() );
    SW_REQUIRE_TRUE( pAnimator->crossfade( hashed_string( "Run" ), LoopMode::Loop, Duration::fromSeconds( 1.0f ) ) );
    manager.update( GameSeconds{ 0.25f } );

    const float32 alpha = pAnimator->getGraphPlayer().getPlayer().getBlendAlpha();
    SW_REQUIRE_TRUE( 0.0f < alpha && alpha < 1.0f );

    AnimationDebugState state;
    pMesh->collectDebugState( state );
    SW_REQUIRE_EQUAL( size_t{ 4 }, state._listLayer.size() );

    const AnimationDebugLayer& base = state._listLayer[0];
    SW_EXPECT_TRUE( base._name == hashed_string( "Base" ) && base._mask.empty() );
    SW_EXPECT_TRUE( base._from == hashed_string( "Walk" ) && base._to == hashed_string( "Run" ) );
    SW_EXPECT_NEAR( alpha, base._blendAlpha, 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f - alpha, base._fadeRemaining, 1.0e-4f ); // 섞임 길이 1 초
    SW_REQUIRE_EQUAL( size_t{ 2 }, base._listClip.size() );
    SW_EXPECT_TRUE( base._listClip[0]._name == hashed_string( "Walk" ) && base._listClip[1]._name == hashed_string( "Run" ) );
    SW_EXPECT_NEAR( 1.0f - alpha, base._listClip[0]._weight, 1.0e-4f );
    SW_EXPECT_NEAR( alpha, base._listClip[1]._weight, 1.0e-4f );
    SW_EXPECT_FALSE( base.makeTransitionText().empty() );

    static constexpr const utf8* kArrName[]{ "Arms", "Gaze", "Flinch" };
    static constexpr const utf8* kArrMask[]{ "UpperBody", "Head", "Bone4" };
    static constexpr const utf8* kArrClip[]{ "Aim", "Look", "Flinch" };
    static constexpr float32     kArrWeight[]{ 0.5f, 0.75f, 0.25f };
    for ( size_t upperIndex = 0; upperIndex < 3; ++upperIndex )
    {
        const AnimationDebugLayer& layer = state._listLayer[upperIndex + 1];
        SW_EXPECT_TRUE( layer._name == hashed_string( kArrName[upperIndex] ) );
        SW_EXPECT_TRUE( layer._mask == hashed_string( kArrMask[upperIndex] ) );
        SW_EXPECT_NEAR( kArrWeight[upperIndex], layer._weight, 1.0e-4f );
        SW_REQUIRE_EQUAL( size_t{ 1 }, layer._listClip.size() );
        SW_EXPECT_TRUE( layer._listClip[0]._name == hashed_string( kArrClip[upperIndex] ) );
        SW_EXPECT_NEAR( 1.0f, layer._listClip[0]._weight, 1.0e-4f );
        SW_EXPECT_TRUE( layer._to.empty() && layer.makeTransitionText().empty() );
    }
    SW_EXPECT_TRUE( state._listLayer[1].makeClipText() == "Aim 100%" );
    manager.endPlay();
}

SW_TEST_FILE_END()
