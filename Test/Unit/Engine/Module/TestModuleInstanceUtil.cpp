// ModuleInstanceUtilTest — 모듈 인스턴스를 만들고 내리는 공통 절차(nogpu): 내리기가 푼 서비스 묶기를 만들기가 늘 다시 한다(게임 재시작 · 장치 교체 · 리로드가 같은 길).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Module/GameAPI.h"
#include "Engine/Base/Module/IHostDevLayer.h"
#include "Engine/Module/ModuleInstanceUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestModuleInstanceUtil )

using namespace sw;

// 셸 동작(디버그 키 입력 맵)은 게임이 멈춘 동안에도 돈다. 호스트가 게임 시간을 넘기면 정지 중 입력 맵의 누르기 시간이 흐르지 않는다.
static_assert( std::is_invocable_v<decltype( &IHostDevLayer::pollShellActions ), IHostDevLayer&, RealSeconds, HostKind> );
static_assert( std::is_invocable_v<decltype( &IHostDevLayer::pollShellActions ), IHostDevLayer&, GameSeconds, HostKind> == false );
static_assert( std::is_invocable_v<decltype( &IHostDevLayer::pollShellActions ), IHostDevLayer&, float32, HostKind> == false );

namespace
{
    /** @brief 표 항목 대역입니다. 묶인 범위와 만든 수를 적는다(C 함수 포인터라 정적 칸에 둔다). */
    struct StubGameModule
    {
        static inline int32                    s_instance{ 0 };
        static inline const ISubsystemLocator* s_pBoundServices{ nullptr };
        static inline uint32                   s_createCount{ 0 };

        static GameHandle create()
        {
            ++s_createCount;
            return &s_instance;
        }
        static void destroy( GameHandle /*game*/ ) {}
        static bool initialize( GameHandle /*game*/, WindowHandle /*window*/ ) { return true; }
        static void registerService( const ISubsystemLocator* pService ) { s_pBoundServices = pService; }

        static GameAPI makeAPI()
        {
            s_pBoundServices = nullptr;
            s_createCount    = 0;
            GameAPI api{};
            api.create          = &create;
            api.destroy         = &destroy;
            api.initialize      = &initialize;
            api.registerService = &registerService;
            return api;
        }
    };
} // namespace

/** @brief [ModuleInstanceUtilTest] 표를 둔 채 내렸다 다시 만들어도(게임 재시작 · 장치 교체) 새 인스턴스는 서비스 범위에 묶인다 — 예전 재시작은 묶지 않아 새 게임이 엔진 폴백 창구로 돌았다 */
SW_TEST_CASE( ModuleInstanceUtilTest, RecreateAfterDestroyRebindsServices )
{
    GameAPI             api = StubGameModule::makeAPI();
    SubsystemCollection services;
    const auto          linkSubsystemSlots = [&api, &services]()
    { api.registerService( &services ); };
    const auto initialize = [&api]( GameHandle game )
    { return api.initialize( game, nullptr ); };
    GameHandle game = nullptr;

    SW_REQUIRE_TRUE( ModuleInstanceUtil::createInstance( api, game, linkSubsystemSlots, initialize, nullptr, false, "Game" ) );
    SW_EXPECT_TRUE( StubGameModule::s_pBoundServices == &services );

    ModuleInstanceUtil::destroyInstance( api, game, false, []() {} );
    SW_EXPECT_NULL( StubGameModule::s_pBoundServices ); // 내리기는 늘 묶기를 푼다
    SW_EXPECT_NULL( game );

    SW_REQUIRE_TRUE( ModuleInstanceUtil::createInstance( api, game, linkSubsystemSlots, initialize, nullptr, false, "Game" ) );
    SW_EXPECT_TRUE_MSG( StubGameModule::s_pBoundServices == &services, "the recreated instance must see the host service scope again" );
    SW_EXPECT_EQUAL( StubGameModule::s_createCount, uint32( 2 ) );
    ModuleInstanceUtil::destroyInstance( api, game, true, []() {} );
}

/** @brief [ModuleInstanceUtilTest] 디바이스가 있어야 하는데 없으면 묶지도 만들지도 않는다 */
SW_TEST_CASE( ModuleInstanceUtilTest, MissingDeviceBindsNothing )
{
    SW_EXPECT_LOG( "ModuleInstanceUtil.NoRHIDeviceInstance" );
    GameAPI    api        = StubGameModule::makeAPI();
    uint32     linkCount  = 0;
    const auto countLinks = [&linkCount]()
    { ++linkCount; };
    const auto initialize = []( GameHandle /*game*/ )
    { return true; };
    GameHandle game = nullptr;
    SW_EXPECT_FALSE( ModuleInstanceUtil::createInstance( api, game, countLinks, initialize, nullptr, true, "Game" ) );
    SW_EXPECT_EQUAL( linkCount, uint32( 0 ) );
    SW_EXPECT_EQUAL( StubGameModule::s_createCount, uint32( 0 ) );
    SW_EXPECT_NULL( game );
}

SW_TEST_FILE_END()
