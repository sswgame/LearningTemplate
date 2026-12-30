// AnimationLODViewsTest — 애니메이션 LOD 의 뷰 입력: 뷰를 받은 뒤 뷰가 0 개인 프레임은 판정하지 않고 지난 등급을 둔다(메시 LOD · 텍스처 스트리밍과 같은 `LODViewSet::hasViewToMeasure`, nogpu).
#include "pch.h"

#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Rendering/Graphics/View/LODView.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/SpotLightComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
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
        bool              _bShadowCaster{ false };

        bool tryGetAnimationLODBounds( float3& outCenter, float32& outRadius ) const override
        {
            outCenter = _center;
            outRadius = 1.0f;
            return true;
        }
        bool   isRendered() const override { return true; }
        uint32 getSignificanceFramePeriod() const override { return _significancePeriod; }
        bool   isShadowCaster() const override { return _bShadowCaster; }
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

/** @brief [AnimationLODViewsTest] 게임이 낮게 본 오브젝트의 갱신 주기는 화면 크기가 큰 유닛에도 걸리고, 건너뛴 프레임은 보간한다 */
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

SW_TEST_FILE_END()
