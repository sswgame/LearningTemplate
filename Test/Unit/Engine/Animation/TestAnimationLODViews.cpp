// AnimationLODViewsTest — 애니메이션 LOD 의 뷰 입력: 뷰를 받은 뒤 뷰가 0 개인 프레임은 판정하지 않고 지난 등급을 둔다(메시 LOD · 텍스처 스트리밍과 같은 `LODViewSet::hasViewToMeasure`, nogpu).
#include "pch.h"

#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Rendering/Graphics/View/LODView.h"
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

        bool findAnimationLODBounds( float3& outCenter, float32& outRadius ) const override
        {
            outCenter = float3{};
            outRadius = 1.0f;
            return true;
        }
        bool isRendered() const override { return true; }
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
    const Subscription  registration = animation.registerLODClient( &client );

    animation.setLODViews( vector<LODView>{ test::LODTestView::make() } );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_EQUAL( 1u, client._applyCount );
    SW_REQUIRE_TRUE( client._lastState._bVisible == SW_TRUE );

    animation.setLODViews( vector<LODView>{} );
    animation.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, client._applyCount ); // 이 프레임은 판정을 내지 않았다
    SW_EXPECT_TRUE( client._lastState._bVisible == SW_TRUE );
}

SW_TEST_FILE_END()
