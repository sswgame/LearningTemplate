// AnimationLODViewsTest — 애니메이션 LOD 의 뷰 입력: 뷰를 받은 뒤 뷰가 0 개인 프레임은 판정하지 않고 지난 등급을 둔다(메시 LOD · 텍스처 스트리밍과 같은 `LODViewSet::hasViewToMeasure`, nogpu).
#include "pch.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationCrowd.h"
#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"
#include "Engine/Rendering/Graphics/View/LODView.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/SpotLightComponent.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/PlatformFileUtilTestAccess.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshTestShapes.h"
#include "Unit/Engine/Rendering/Graphics/View/LODTestView.h"

SW_TEST_FILE_BEGIN( TestAnimationLODViews )

using namespace sw;

namespace
{
    /** @brief 원점의 반지름 1 경계 구를 내고 받은 판정을 세는 LOD 클라이언트입니다. */
    class CountingLODClient final : public IAnimationLODClient
    {
    public:
        AnimationLODState _lastState{};
        uint32            _applyCount{ 0 };
        float3            _center{};
        uint32            _significancePeriod{ 1 };
        mutable uint32    _significanceAskCount{ 0 };
        bool              _bShadowCaster{ false };
        bool              _bBonesWhenNotRendered{ false };

        bool tryGetAnimationLODBounds( float3& outCenter, float32& outRadius ) const override
        {
            outCenter = _center;
            outRadius = 1.0f;
            return true;
        }
        bool   isRendered() const override { return true; }
        uint32 getSignificanceFramePeriod() const override
        {
            ++_significanceAskCount; // 클라이언트 하나는 워커 하나가 판정한다
            return _significancePeriod;
        }
        bool   isShadowCaster() const override { return _bShadowCaster; }
        bool   shouldUpdateBonesWhenNotRendered() const override { return _bBonesWhenNotRendered; }
        void applyAnimationLOD( const AnimationLODState& state ) override
        {
            _lastState = state;
            ++_applyCount;
        }
    };
} // namespace

/**
 * @brief [AnimationLODViewsTest] 뷰를 받은 뒤 빈 뷰 목록이 온 프레임(카메라를 지운 프레임)은 판정하지 않는다 — 지난 등급이 남고 화면 밖 등급으로 가지 않는다
 * @details 빈 목록을 "뷰를 받았다" 로 치면 화면 크기 0 으로 판정해 모든 유닛이 화면 밖 등급이 됐다. 뷰가 없는 것은 "모른다" 이지 "멀다" 가 아니다.
 */
SW_TEST_CASE( AnimationLODViewsTest, EmptyViewListKeepsLastGrade )
{
    LODViewSet views{};
    SW_REQUIRE_FALSE( views.hasViewToMeasure() );
    views._pendingView = test::LODTestView::make();
    SW_REQUIRE_TRUE( views.hasViewToMeasure() ); // 대기 뷰만 있어도 잰다

    GameObjectManager   manager;
    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    CountingLODClient   client;
    const Subscription  registration = animation.getLODBudget().registerClient( &client );

    animation.setLODViews( vector<LODView>{ test::LODTestView::make() } );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_EQUAL( 1u, client._applyCount );
    SW_REQUIRE_TRUE( client._lastState._bVisible == SW_TRUE );

    animation.setLODViews( vector<LODView>{} );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, client._applyCount ); // 이 프레임은 판정을 내지 않았다
    SW_EXPECT_TRUE( client._lastState._bVisible == SW_TRUE );
}

/**
 * @brief [AnimationLODViewsTest] LOD 판정의 첫 프레임이 파일을 열지 않는다
 * @details 표는 기동이 읽어 둔다. 변이: 씬마다 첫 판정 때 표를 읽는 꼴로 되돌리면 연 파일 수가 0 이 아니다(새 씬이 뜬 플레이 프레임마다 게임 스레드가 디스크를 기다렸다).
 */
SW_TEST_CASE( AnimationLODViewsTest, FirstUpdateOpensNoFile )
{
    GameObjectManager   manager;
    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    CountingLODClient   client;
    const Subscription  registration = animation.getLODBudget().registerClient( &client );
    animation.setLODViews( vector<LODView>{ test::LODTestView::make() } );

    const test::ScopedFileOpenCounter counter;
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, client._applyCount );
    SW_EXPECT_TRUE( AnimationCrowdSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._variationsPerClip >= 1u );
    SW_EXPECT_EQUAL( 0u, counter.getOpenCount() );
}

/**
 * @brief [AnimationLODViewsTest] 판정과 적용을 워커에 나눠도 클라이언트마다 제 상태를 한 번 받고, 예산이 고른 주기까지 직렬과 같다
 * @details 화면 밖 유닛을 섞어 예산 순번(보이는 것만 센다)이 칸 번호와 어긋나게 한다. 변이: 적용이 칸 번호 대신 도착 차례로 상태를 고르면 진다.
 */
SW_TEST_CASE( AnimationLODViewsTest, ParallelApplyMatchesSerial )
{
    constexpr uint32                      kClientCount = 600;
    vector<vector<AnimationLODState>>     listRun; // [0] 직렬, [1] 병렬
    for ( const ParallelForWrapFunction pWrapper : { ParallelForWrapFunction{ &ParallelForTestUtil::runSerially }, ParallelForWrapFunction{ &ParallelForTestUtil::runOnWorkers } } )
    {
        GameObjectManager                     manager;
        AnimationSubsystem&                   animation = manager.getSubsystem<AnimationSubsystem>();
        vector<unique_ptr<CountingLODClient>> listClient;
        vector<Subscription>                  listRegistration;
        for ( uint32 index = 0; index < kClientCount; ++index )
        {
            listClient.push_back( make_unique<CountingLODClient>() );
            const float32 depth             = static_cast<float32>( ( index * 7u ) % 90u );
            listClient.back()->_center      = float3{ 0.0f, 0.0f, index % 3u == 0u ? -30.0f - depth : depth }; // 셋에 하나는 눈(0, 0, -10) 뒤다
            listRegistration.push_back( animation.getLODBudget().registerClient( listClient.back().get() ) );
        }
        animation.setLODViews( vector<LODView>{ test::LODTestView::make() } );

        const ScopedParallelForWrapper wrapper{ pWrapper };
        animation.update( GameSeconds{ 1.0f / 60.0f } );
        vector<AnimationLODState> listState;
        uint32                    wrongCount = 0;
        for ( const unique_ptr<CountingLODClient>& client : listClient )
        {
            wrongCount += client->_applyCount != 1u ? 1u : 0u;
            listState.push_back( client->_lastState );
        }
        SW_EXPECT_EQUAL( 0u, wrongCount );
        listRun.push_back( std::move( listState ) );
    }

    SW_REQUIRE_EQUAL( size_t{ 2 }, listRun.size() );
    uint32 visibleCount  = 0;
    uint32 mismatchCount = 0;
    for ( uint32 index = 0; index < kClientCount; ++index )
    {
        const AnimationLODState& serial   = listRun[0][index];
        const AnimationLODState& parallel = listRun[1][index];
        const bool               bSame    = serial._screenSize == parallel._screenSize && serial._updateRateDivisor == parallel._updateRateDivisor && serial._lodGrade == parallel._lodGrade &&
                                            serial._bInterpolate == parallel._bInterpolate && serial._bVisible == parallel._bVisible;
        visibleCount += serial._bVisible == SW_TRUE ? 1u : 0u;
        mismatchCount += bSame ? 0u : 1u;
    }
    SW_EXPECT_EQUAL( 0u, mismatchCount );
    SW_EXPECT_TRUE( 0u < visibleCount && visibleCount < kClientCount );
}

/**
 * @brief [AnimationLODViewsTest] 게임이 낮게 본 오브젝트의 갱신 주기는 화면 크기가 큰 유닛에도 걸리고, 건너뛴 프레임은 보간한다
 * @details 씬에 중요도 컴포넌트가 없으면 유닛에게 묻지 않는다(군중 1,000 명이 프레임마다 제 컴포넌트 목록을 훑었다). 컴포넌트가 생긴 다음 판정부터 따른다.
 */
SW_TEST_CASE( AnimationLODViewsTest, SignificancePeriodLowersTheUpdateRate )
{
    GameObjectManager   manager;
    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    CountingLODClient   client;
    client._significancePeriod      = 4;
    const Subscription registration = animation.getLODBudget().registerClient( &client );

    animation.setLODViews( vector<LODView>{ test::LODTestView::make() } );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_EQUAL( 1u, client._applyCount );
    SW_EXPECT_EQUAL( 0u, client._significanceAskCount );
    SW_EXPECT_TRUE( client._lastState._updateRateDivisor < 4u );

    SW_REQUIRE_NOT_NULL( manager.createGameObject( hashed_string( "Rated" ) )->addComponent<SignificanceComponent>() );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_EQUAL( 2u, client._applyCount );
    SW_EXPECT_TRUE( client._lastState._updateRateDivisor >= 4u );
    SW_EXPECT_TRUE( client._lastState._bInterpolate == SW_TRUE );
}

/** @brief [AnimationLODViewsTest] 카메라 뒤에 있어도 그림자가 화면에 드리우는 유닛은 보이는 것으로 친다. 그림자를 드리우지 않으면 화면 밖이다 */
SW_TEST_CASE( AnimationLODViewsTest, ShadowCasterBehindTheCameraStaysVisible )
{
    GameObjectManager          manager;
    DirectionalLightComponent* pSun = manager.createGameObject( hashed_string( "Sun" ) )->addComponent<DirectionalLightComponent>();
    SW_REQUIRE_TRUE( pSun != nullptr );
    pSun->setLocalLightDirection( float3{ 0.0f, 0.0f, 1.0f } );
    pSun->setShadowViewDistance( 100.0f );

    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    CountingLODClient   caster;
    CountingLODClient   other;
    caster._center                        = float3{ 0.0f, 0.0f, -30.0f };
    caster._bShadowCaster                 = true;
    other._center                         = caster._center;
    const Subscription casterRegistration = animation.getLODBudget().registerClient( &caster );
    const Subscription otherRegistration  = animation.getLODBudget().registerClient( &other );

    animation.setLODViews( vector<LODView>{ test::LODTestView::make() } );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_EQUAL( 1u, caster._applyCount );
    SW_REQUIRE_EQUAL( 1u, other._applyCount );
    SW_EXPECT_TRUE( caster._lastState._bVisible == SW_TRUE );
    SW_EXPECT_TRUE( caster._lastState._screenSize > 0.0f );
    SW_EXPECT_TRUE( other._lastState._bVisible == SW_FALSE );
}

/** @brief [AnimationLODViewsTest] 방향광이 없어도 점광 그림자가 화면에 드리우는 화면 밖 유닛은 보인다. 그림자를 끄거나 빛이 닿지 않으면 화면 밖이다 */
SW_TEST_CASE( AnimationLODViewsTest, PointLightShadowKeepsOffscreenCasterVisible )
{
    GameObjectManager    manager;
    PointLightComponent* pLamp = manager.createGameObject( hashed_string( "Lamp" ) )->addComponent<PointLightComponent>();
    SW_REQUIRE_TRUE( pLamp != nullptr );
    pLamp->setLocalPosition( float3{ 0.0f, 0.0f, -40.0f } );
    pLamp->setRadius( 60.0f );
    pLamp->setCastShadows( true );

    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    CountingLODClient   caster;
    caster._center                  = float3{ 0.0f, 0.0f, -30.0f };
    caster._bShadowCaster           = true;
    const Subscription registration = animation.getLODBudget().registerClient( &caster );
    animation.setLODViews( vector<LODView>{ test::LODTestView::make() } );

    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( caster._lastState._bVisible == SW_TRUE );

    pLamp->setCastShadows( false );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( caster._lastState._bVisible == SW_FALSE );

    pLamp->setCastShadows( true );
    pLamp->setRadius( 5.0f );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( caster._lastState._bVisible == SW_FALSE );
}

/**
 * @brief [AnimationLODViewsTest] 지역 빛의 그림자는 멀수록 넓어진다 — 빛 가까이의 유닛(반지름 1, 거리 1.2)은 끝이 뷰 밖으로 비껴가도 넓어진 그림자가 걸린다
 * @details 유닛 반지름을 그대로 늘이면 가까운 면 바깥(-1.74)이라 놓친다. 끝 반지름은 1 × 9 / 1.2 = 7.5 다.
 */
SW_TEST_CASE( AnimationLODViewsTest, LocalShadowWidensWithDistance )
{
    GameObjectManager    manager;
    PointLightComponent* pLamp = manager.createGameObject( hashed_string( "Lamp" ) )->addComponent<PointLightComponent>();
    SW_REQUIRE_TRUE( pLamp != nullptr );
    pLamp->setLocalPosition( float3{ 0.0f, 0.0f, -18.0f } );
    pLamp->setRadius( 9.0f );
    pLamp->setCastShadows( true );

    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    CountingLODClient   caster;
    caster._center                  = float3{ 0.85f, 0.0f, -17.15f };
    caster._bShadowCaster           = true;
    const Subscription registration = animation.getLODBudget().registerClient( &caster );
    animation.setLODViews( vector<LODView>{ test::LODTestView::make() } );

    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( caster._lastState._bVisible == SW_TRUE );
}

/**
 * @brief [AnimationLODViewsTest] 스킨 메시는 메시 LOD 단계가 그대로여도 다음 합류에서 화면 밖 표시(`setSkinResultOptional`)를 받는다
 * @details 메시 LOD 적용은 바뀌는 칸만 하는데 표시는 단계와 따로 바뀐다. 두 거친 단계의 오차를 아주 작게 둬 화면 안에서도 가장 거친 단계라, 뷰 밖으로 옮겨도 단계가 같다.
 *          변이: 적용 목록에서 스킨 칸을 빼면 마지막 단언이 진다.
 */
SW_TEST_CASE( AnimationLODViewsTest, SkinnedMeshGetsTheOutOfViewMarkWithoutALevelChange )
{
    shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setGeometry( test::MeshTestShapes::makeQuadVertices(), vector<uint32>{ 0, 1, 2, 0, 2, 3 } ) );
    vector<MeshSkinVertex> listSkin( mesh->getVertexCount() );
    for ( MeshSkinVertex& skin : listSkin )
    {
        skin._arrWeight[0] = 1.0f;
    }
    SW_REQUIRE_TRUE( mesh->setSkin( listSkin, MeshSkinBinding::makeIdentity( 2u ) ) );
    vector<MeshLODLevel> listLevel;
    for ( const float32 error : { 1.0e-7f, 2.0e-7f } )
    {
        MeshLODLevel level{};
        level._listVertex = test::MeshTestShapes::makeQuadVertices();
        level._listVertex.resize( 3 );
        MeshTangentBuilder::computeTangents( level._listVertex );
        level._listSkinVertex = listSkin;
        level._listSkinVertex.resize( 3 );
        level._listIndex = vector<uint32>{ 0, 1, 2 };
        level._error     = error;
        listLevel.push_back( std::move( level ) );
    }
    SW_REQUIRE_TRUE( mesh->setLODs( std::move( listLevel ) ) );

    shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    (void)skeleton->addBone( hashed_string( "root" ), -1, BoneTransform{} );
    (void)skeleton->addBone( hashed_string( "arm" ), 0, BoneTransform{} );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "LODSkin" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( skeleton );
    pMesh->setSkinSourceMesh( mesh );
    manager.mergePendingAdds();
    manager.flushSceneTransforms();
    SW_REQUIRE_TRUE( pMesh->getSkinSlot() != constant::InvalidIndex::kUint32 );

    MeshLODSubsystem& lodSystem = manager.getSubsystem<MeshLODSubsystem>();
    lodSystem.setViews( vector<LODView>{ test::LODTestView::make() } );
    lodSystem.update( GameSeconds{ 0.0f } );
    lodSystem.completeFrameJob();
    SW_REQUIRE_EQUAL( 2u, pMesh->getLODIndex() );
    SW_REQUIRE_FALSE( pMesh->isSkinResultOptional() );

    pMesh->setWorldPosition( float3{ 0.0f, 0.0f, -200.0f } ); // 눈(0, 0, -10) 뒤. 순간이동이 아니라 다음 합류에서 적용한다
    manager.flushSceneTransforms();
    lodSystem.update( GameSeconds{ 0.0f } );
    lodSystem.completeFrameJob();
    SW_EXPECT_EQUAL( 2u, pMesh->getLODIndex() );
    SW_EXPECT_TRUE( pMesh->isSkinResultOptional() );
}

/** @brief [AnimationLODViewsTest] 스포트는 원뿔 안의 유닛만 그림자를 드리운다 */
SW_TEST_CASE( AnimationLODViewsTest, SpotLightShadowNeedsCasterInsideCone )
{
    GameObjectManager   manager;
    SpotLightComponent* pSpot = manager.createGameObject( hashed_string( "Spot" ) )->addComponent<SpotLightComponent>();
    SW_REQUIRE_TRUE( pSpot != nullptr );
    pSpot->setLocalPosition( float3{ 0.0f, 0.0f, -40.0f } );
    pSpot->setRadius( 60.0f );
    pSpot->setCastShadows( true );
    pSpot->setLocalLightDirection( float3{ 0.0f, 0.0f, 1.0f } );

    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    CountingLODClient   caster;
    caster._center                  = float3{ 0.0f, 0.0f, -30.0f };
    caster._bShadowCaster           = true;
    const Subscription registration = animation.getLODBudget().registerClient( &caster );
    animation.setLODViews( vector<LODView>{ test::LODTestView::make() } );

    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( caster._lastState._bVisible == SW_TRUE );

    pSpot->setLocalLightDirection( float3{ 0.0f, 0.0f, -1.0f } );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( caster._lastState._bVisible == SW_FALSE );
}

/** @brief [AnimationLODViewsTest] 호스트가 정하는 뷰(CCTV)는 그 뷰에만 보이는 유닛을 보이게 하지만, 판정 유닛의 주기는 바꾸지 않는다 — 포즈와 히트박스가 CCTV 가 그리는 프레임을 따라가지 않는다 */
SW_TEST_CASE( AnimationLODViewsTest, HostDrivenViewDoesNotChangeAlwaysRefreshedUnits )
{
    GameObjectManager   manager;
    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    CountingLODClient   boneClient;
    CountingLODClient   drawnOnly;
    boneClient._bBonesWhenNotRendered    = true;
    const Subscription boneRegistration  = animation.getLODBudget().registerClient( &boneClient );
    const Subscription drawnRegistration = animation.getLODBudget().registerClient( &drawnOnly );

    LODView view      = test::LODTestView::make();
    view._bHostDriven = SW_TRUE;
    animation.setLODViews( vector<LODView>{ view } );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_EQUAL( 1u, boneClient._applyCount );
    SW_EXPECT_TRUE( boneClient._lastState._bVisible == SW_FALSE );
    SW_EXPECT_TRUE( drawnOnly._lastState._bVisible == SW_TRUE );

    view._bHostDriven = SW_FALSE;
    animation.setLODViews( vector<LODView>{ view } );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( boneClient._lastState._bVisible == SW_TRUE );
}

SW_TEST_FILE_END()
