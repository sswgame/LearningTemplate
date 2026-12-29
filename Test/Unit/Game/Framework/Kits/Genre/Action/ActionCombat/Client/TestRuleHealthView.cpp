// RuleHealthViewTest: 키트 규칙 체력의 뷰(`RuleHealthViewComponent`): 디렉터가 넣은 스냅숏이 같은 오브젝트의 HP 바(공용 체력 소비자)에 체력 원천 계약으로 간다(nogpu, 마커 없음 — 플레이를 시작하지 않는다).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Marker/HealthBarComponent.h"
#include "Game/Framework/Kits/Genre/Action/ActionCombat/Component/RuleHealthViewComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Client/Marker/HealthBarComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestRuleHealthView )

using namespace sw;

namespace
{
    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
    constexpr const utf8* kHasSnapshotField = "_bHasSnapshot";

    /** @brief 체력 뷰와 HP 바를 단 모습 오브젝트 하나입니다. */
    struct RuleHealthViewFixture
    {
        GameObjectManager        _manager;
        RuleHealthViewComponent* _pView{ nullptr };
        HealthBarComponent*      _pBar{ nullptr };

        RuleHealthViewFixture()
        {
            GameObject* const pObject = _manager.createGameObject( hashed_string( "UnitView" ) );
            _pView                    = pObject->addComponent<RuleHealthViewComponent>();
            _pBar                     = pObject->addComponent<HealthBarComponent>();
        }
    };
} // namespace

/** @brief [RuleHealthViewTest] 스냅숏 전에는 체력이 없는 주인으로 읽혀 HP 바가 저장된 비율을 쓴다 — 0 을 지어내 쓰러짐으로 보이지 않는다 */
SW_TEST_CASE( RuleHealthViewTest, BeforeSnapshotReadsAsNoHealth )
{
    RuleHealthViewFixture fixture;
    SW_REQUIRE_TRUE( fixture._pView != nullptr && fixture._pBar != nullptr );
    const HealthReading reading = fixture._pView->getHealthReading();
    SW_EXPECT_TRUE( reading._bHasHealth == SW_FALSE );
    SW_EXPECT_TRUE( reading._bDead == SW_FALSE );
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *fixture._pView, kHasSnapshotField ) );
}

/** @brief [RuleHealthViewTest] 첫 스냅숏은 연출 없이(Reset) 그 비율로 두고, 바뀐 스냅숏은 목표만 옮긴다(Changed) — HP 바가 규칙 체력을 따라간다 */
SW_TEST_CASE( RuleHealthViewTest, SnapshotDrivesHealthBar )
{
    RuleHealthViewFixture fixture;
    SW_REQUIRE_TRUE( fixture._pView != nullptr && fixture._pBar != nullptr );
    HealthBarComponentTestAccess::resetRatio( *fixture._pBar, 1.0f );

    fixture._pView->applySnapshot( 80.0f, 100.0f );
    SW_EXPECT_TRUE( test::ReflectedFieldRead::read<bool>( *fixture._pView, kHasSnapshotField ) );
    SW_EXPECT_NEAR( 0.8f, fixture._pBar->getTargetRatio(), 1.0e-6f );
    SW_EXPECT_NEAR( 0.8f, fixture._pBar->getHPRatio(), 1.0e-6f );                                                  // Reset — 흔적 없이 바로 그 길이
    SW_EXPECT_NEAR( 0.8f, fixture._pView->getOwner().findInterface<IHealthSource>()->getHealthRatio(), 1.0e-6f ); // 체력 원천은 인터페이스로 찾힌다

    fixture._pView->applySnapshot( 30.0f, 100.0f );
    SW_EXPECT_NEAR( 0.3f, fixture._pBar->getTargetRatio(), 1.0e-6f );
    SW_EXPECT_NEAR( 0.8f, fixture._pBar->getHPRatio(), 1.0e-6f ); // Changed — 채움은 틱이 옮긴다
}

/** @brief [RuleHealthViewTest] 같은 값의 스냅숏은 알리지 않는다 — 디렉터가 매 걸음 넣어도 HP 바의 목표를 다시 쓰지 않는다 */
SW_TEST_CASE( RuleHealthViewTest, SameSnapshotDoesNotNotify )
{
    RuleHealthViewFixture fixture;
    SW_REQUIRE_TRUE( fixture._pView != nullptr && fixture._pBar != nullptr );
    fixture._pView->applySnapshot( 50.0f, 100.0f );
    HealthBarComponentTestAccess::setTargetRatio( *fixture._pBar, 0.9f ); // 알림이 오면 0.5 로 돌아간다
    fixture._pView->applySnapshot( 50.0f, 100.0f );
    SW_EXPECT_NEAR( 0.9f, fixture._pBar->getTargetRatio(), 1.0e-6f );
}

/** @brief [RuleHealthViewTest] 체력 0 의 스냅숏은 쓰러짐(Died)으로 읽히고 HP 바가 0 을 향한다. 다시 연 판(resetSnapshot)은 연출 없이 가득으로 돌아온다 */
SW_TEST_CASE( RuleHealthViewTest, ZeroIsDeathAndResetStartsOver )
{
    RuleHealthViewFixture fixture;
    SW_REQUIRE_TRUE( fixture._pView != nullptr && fixture._pBar != nullptr );
    fixture._pView->applySnapshot( 100.0f, 100.0f );
    fixture._pView->applySnapshot( 0.0f, 100.0f );
    SW_EXPECT_TRUE( fixture._pView->getHealthReading()._bDead == SW_TRUE );
    SW_EXPECT_NEAR( 0.0f, fixture._pBar->getTargetRatio(), 1.0e-6f );

    fixture._pView->resetSnapshot();
    fixture._pView->applySnapshot( 100.0f, 100.0f );
    SW_EXPECT_NEAR( 1.0f, fixture._pBar->getHPRatio(), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, fixture._pBar->getRemainRatio(), 1.0e-6f );
}

SW_TEST_FILE_END()
