// TickIntervalTest — 형식이 선언한 틱 주기(`Component::kTickInterval`) · 서브틱 주기가 모드와 무관하게 씬의 시간과 id 의 위상으로만 차례를 정하는지,
// 같은 주기의 컴포넌트가 프레임에 흩어지는지 본다(nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Tick/TickBatchRegistrySubsystem.h"
#include "Engine/World/Object/GameObject/Tick/TickRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickSchedule.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/Component/ComponentTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/Tick/TickRegistryTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/TickModeMoverTestComponent.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestTickInterval )

using namespace sw;

namespace
{
    constexpr float32 kFrameSeconds     = 1.0f / 64.0f; // 주기(0.125 초)가 딱 여덟 프레임이다
    constexpr uint32  kFramesPerTick    = 8;
    constexpr uint32  kFramesPerSlow    = 32;
    constexpr uint32  kObjectCount      = 64;
    constexpr uint32  kPeriodCount      = 4;
    constexpr uint32  kMaxTicksPerFrame = 10;                                                          // 64 개를 여덟 프레임에 고르게 나누면 8 — 황금비 위상의 편차는 둘을 넘지 않는다
    constexpr float32 kIntervalSeconds  = TickIntervalTestComponent::kTickInterval.toSecondsFloat32(); // 씬 시간(float 초)으로 견주는 주기

    /** @brief 주기 컴포넌트 여럿을 둔 씬입니다. 일괄 경로 · 기준 길(오브젝트 칸) · 메인 모드(같은 오브젝트에 Main 형식)로 나눠 세운다. */
    struct TickIntervalFixture
    {
        TickBatchRegistrySubsystem         _batchRegistry;
        TickBatchRegistrySubsystem::Entry  _intervalEntry{ TickBatchOf<TickIntervalTestComponent>::makeDeclaredTickEntry() };
        TickBatchRegistrySubsystem::Entry  _mainEntry{ &TickModeMainTestComponent::StaticType, nullptr, TickMode::Main };
        GameObjectManager                  _manager;
        Subscription                       _intervalBinding; ///< 매니저보다 뒤에 두어 매니저보다 먼저 등록을 지운다
        Subscription                       _mainBinding;
        vector<TickIntervalTestComponent*> _listComponent;
        uint32                             _frame = 0;

        TickIntervalFixture( bool bBatchPath, bool bMainMode )
            : _manager{ makeServices( _batchRegistry ) }
            , _intervalBinding{ _batchRegistry.subscribeEntry( _intervalEntry ) }
            , _mainBinding{ _batchRegistry.subscribeEntry( _mainEntry ) }
        {
            SW_EXPECT_TRUE( _intervalBinding.isActive() );
            SW_EXPECT_TRUE( _mainBinding.isActive() );
            TickRegistryTestAccess::setBatchPathEnabled( _manager.getTickRegistry(), bBatchPath );
            for ( uint32 index = 0; index < kObjectCount; ++index )
            {
                GameObject*                pObject    = _manager.createGameObject( hashed_string( "Interval" ) );
                TickIntervalTestComponent* pComponent = pObject->addComponent<TickIntervalTestComponent>();
                pComponent->_pFrame                   = &_frame;
                if ( bMainMode )
                    (void)pObject->addComponent<TickModeMainTestComponent>();
                _listComponent.push_back( pComponent );
            }
            _manager.beginPlay();
        }

        TickIntervalFixture( const TickIntervalFixture& )            = delete;
        TickIntervalFixture& operator=( const TickIntervalFixture& ) = delete;

        /** @brief 엔진 서비스 묶음에 이 씬의 일괄 함수 표를 끼웁니다. */
        static SceneEngineSubsystems makeServices( TickBatchRegistrySubsystem& batchRegistry )
        {
            SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
            services._pTickBatchRegistry   = &batchRegistry;
            return services;
        }

        void run( uint32 frameCount, float32 deltaTime )
        {
            for ( uint32 index = 0; index < frameCount; ++index )
            {
                _manager.update( GameSeconds{ deltaTime } );
                ++_frame;
            }
        }
    };

    /** @brief @p pComponent 가 돈 프레임이 id 의 위상으로 셈한 프레임과 같은지 봅니다. */
    bool hasExpectedFrames( const TickIntervalTestComponent& component, uint32 frameCount )
    {
        vector<uint32> listExpected;
        TickFrameTime  time{};
        for ( uint32 frame = 0; frame < frameCount; ++frame )
        {
            time._startSeconds = time._endSeconds;
            time._endSeconds += static_cast<float64>( kFrameSeconds );
            time._deltaTime     = GameSeconds{ kFrameSeconds };
            const TickSchedule turn = TickSchedule::compute( TickIntervalTestComponent::kTickInterval, component.getComponentID(), time );
            for ( uint32 index = 0; index < turn._intervalCount; ++index )
            {
                listExpected.push_back( frame );
            }
        }
        return listExpected == component._listTickFrame;
    }
} // namespace

/**
 * @brief [TickIntervalTest] 주기마다 한 번 돌고 시간 합이 흐른 시간과 같다 — 일괄 · 오브젝트 칸 · 메인 모드가 모두 위상 셈과 같은 프레임에 돈다
 * @details 변이: 한 길이라도 주기를 보지 않으면 매 프레임 돌아 수가 여덟 배가 된다.
 */
SW_TEST_CASE( TickIntervalTest, EveryPathTicksOnTheSameFrames )
{
    const uint32 frameCount = kFramesPerTick * kPeriodCount;
    for ( uint32 path = 0; path < 3; ++path )
    {
        TickIntervalFixture fixture{ path != 1, path == 2 };
        fixture.run( frameCount, kFrameSeconds );
        for ( const TickIntervalTestComponent* pComponent : fixture._listComponent )
        {
            SW_EXPECT_EQUAL( kPeriodCount, pComponent->_tickCount );
            SW_EXPECT_NEAR( static_cast<float32>( frameCount ) * kFrameSeconds, pComponent->_tickElapsedSeconds, 1.0e-5f );
            SW_EXPECT_EQUAL( frameCount / kFramesPerSlow, pComponent->_slowCount );
            SW_EXPECT_TRUE( hasExpectedFrames( *pComponent, frameCount ) );
        }
    }
}

/** @brief [TickIntervalTest] 같은 주기의 컴포넌트가 한 프레임에 몰리지 않는다 — 한 주기 안의 모든 프레임에 고르게 흩어진다 */
SW_TEST_CASE( TickIntervalTest, SameIntervalSpreadsOverFrames )
{
    TickIntervalFixture fixture{ true, false };
    fixture.run( kFramesPerTick, kFrameSeconds );
    uint32 arrCount[kFramesPerTick] = {};
    for ( const TickIntervalTestComponent* pComponent : fixture._listComponent )
    {
        SW_REQUIRE_EQUAL( size_t{ 1 }, pComponent->_listTickFrame.size() );
        ++arrCount[pComponent->_listTickFrame[0]];
    }
    for ( const uint32 count : arrCount )
    {
        SW_EXPECT_TRUE( 0 < count && count <= kMaxTicksPerFrame );
    }
}

/** @brief [TickIntervalTest] 프레임이 주기보다 길면 한 번에 찬 주기 수를 넘기고, 꺼진 동안 찬 주기는 다시 켜진 뒤 몰아 돌지 않는다 */
SW_TEST_CASE( TickIntervalTest, LongFrameCountsIntervalsAndDisabledTimeIsDropped )
{
    TickIntervalFixture            fixture{ true, false };
    TickIntervalTestComponent& component = *fixture._listComponent[0];
    fixture.run( 1, kIntervalSeconds * 3.0f );
    SW_EXPECT_EQUAL( 1u, component._tickCount );
    SW_EXPECT_EQUAL( size_t{ 3 }, component._listTickFrame.size() );
    SW_EXPECT_NEAR( kIntervalSeconds * 3.0f, component._tickElapsedSeconds, 1.0e-5f );

    component.getOwner().setActive( false );
    fixture.run( 10, kIntervalSeconds );
    component.getOwner().setActive( true );
    const uint32 tickCountBefore = component._tickCount;
    fixture.run( 1, kIntervalSeconds );
    SW_EXPECT_EQUAL( tickCountBefore + 1u, component._tickCount );
    SW_EXPECT_EQUAL( size_t{ 4 }, component._listTickFrame.size() );

    fixture.run( 3, 0.0f ); // 멈춘 씬은 주기도 차지 않는다
    SW_EXPECT_EQUAL( tickCountBefore + 1u, component._tickCount );
}

/** @brief [TickIntervalTest] 고정 스텝과 같은 주기는 프레임마다 정확히 한 번이다 — 위상을 흩어도 float 반올림으로 0 · 2 번이 번갈아 나오지 않는다 */
SW_TEST_CASE( TickIntervalTest, FixedStepIntervalFillsOncePerFrame )
{
    constexpr float32 kStep = 1.0f / 60.0f;
    for ( uint64 tickKey = 1; tickKey <= TickSchedule::kPhaseCount; ++tickKey )
    {
        TickFrameTime time{};
        bool          bOncePerFrame = true;
        for ( uint32 frame = 0; frame < 36000; ++frame )
        {
            time._startSeconds = time._endSeconds;
            time._endSeconds += static_cast<float64>( kStep );
            time._deltaTime = GameSeconds{ kStep };
            bOncePerFrame   = bOncePerFrame && TickSchedule::compute( Duration::fromSeconds( kStep ), tickKey, time )._intervalCount == 1u;
        }
        SW_EXPECT_TRUE( bOncePerFrame );
    }
    SW_EXPECT_EQUAL( 90, TickSchedule::computeIntervalCount( Component::kFixedStepTickInterval, Duration::fromMilliseconds( 1500 ), 1 ) );
    SW_EXPECT_EQUAL( 1, TickSchedule::computeIntervalCount( Component::kFixedStepTickInterval, Duration::zero(), 1 ) );
    // 데이터로 줄 수 있는 긴 길이(1e8 초)는 스텝 수가 int32 를 넘는다. 감겨 한 스텝이 되지 않고 int32 최댓값에서 멈춘다.
    SW_EXPECT_EQUAL( MathUtil::kMaxInt32, TickSchedule::computeIntervalCount( Component::kFixedStepTickInterval, Duration::fromSeconds( 100000000 ), 1 ) );
}

/** @brief [TickIntervalTest] 음수 주기의 서브틱은 등록하지 않는다(주기는 Duration 이라 NaN 이 없다) */
SW_TEST_CASE( TickIntervalTest, InvalidSubTickIntervalIsRefused )
{
    SW_EXPECT_LOG( "Component.SubTickInterval" );
    TickIntervalFixture fixture{ true, false };
    SW_EXPECT_FALSE( ComponentTestAccess::registerSubTick( *fixture._listComponent[0], TickGroup::DuringPhysics, 7, TickPhase::Normal, 0, Duration::fromSeconds( -1 ) ).isValid() );
}

SW_TEST_FILE_END()
