#include "pch.h"

#include "Core/Delegate/DelegateSlot.h"

#include "Dev/Tools/Feature/DevFeatureRegistrySubsystem.h"

#include "Framework/TestCaseRegistration.h"

namespace
{
    /** @brief 붙이기 함수가 쥐는 관찰자 칸과 되돌린 횟수입니다. 붙이기 함수는 함수 포인터라 상태를 파일 범위에 둔다. */
    struct DevFeatureProbe
    {
        static inline sw::DelegateSlot<sw::Delegate<void()>> s_observerSlot{};
        static inline int32                                  s_attachCount  = 0;
        static inline int32                                  s_cleanupCount = 0;
        static inline int32                                  s_lastAttached = 0;       ///< 마지막으로 붙은 판(1 = 옛 이미지, 2 = 새 이미지)
        static inline sw::DevFeatureRegistrySubsystem*       s_pRegistry    = nullptr; ///< 시험 칸 기능이 찾는 등록부(엔진 범위 대신)

        static void reset()
        {
            s_attachCount  = 0;
            s_cleanupCount = 0;
            s_lastAttached = 0;
        }

        static bool attach( sw::DevFeatureLease& lease, int32 version )
        {
            ++s_attachCount;
            s_lastAttached = version;
            lease.hold( s_observerSlot.bind( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, []() {} ) ) );
            lease.addCleanup( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, []() { ++s_cleanupCount; } ) );
            return true;
        }
        static bool attachOld( sw::DevFeatureLease& lease ) { return attach( lease, 1 ); }
        static bool attachNew( sw::DevFeatureLease& lease ) { return attach( lease, 2 ); }
        static bool attachFailing( sw::DevFeatureLease& lease )
        {
            lease.addCleanup( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, []() { ++s_cleanupCount; } ) );
            return false;
        }
    };

    const sw::DevFeatureRegistration kOldImage{ "Probe", &DevFeatureProbe::attachOld };
    const sw::DevFeatureRegistration kNewImage{ "Probe", &DevFeatureProbe::attachNew };
    const sw::DevFeatureRegistration kOther{ "Other", &DevFeatureProbe::attachFailing };
} // namespace

// 등록하면 붙고, 빼면(기능 DLL 이 내려가거나 매니페스트에서 빠져 올라오지 않으면) 쥔 관찰자 · 되돌릴 일이 모두 풀린다.
SW_TEST_CASE( DevFeatureRegistryTest, AttachesOnRegisterAndReleasesOnUnregister )
{
    DevFeatureProbe::reset();
    sw::DevFeatureRegistrySubsystem registry;
    registry.setEngineRunning( true );
    SW_REQUIRE_TRUE( registry.registerEntry( &kOldImage ) );
    SW_EXPECT_TRUE( registry.isAttached( "probe" ) );
    SW_EXPECT_TRUE( DevFeatureProbe::s_observerSlot.isBound() );
    SW_EXPECT_EQUAL( size_t{ 2 }, registry.getHeldTokenCount() );
    registry.unregisterEntry( &kOldImage );
    SW_EXPECT_FALSE( registry.isAttached( "Probe" ) );
    SW_EXPECT_FALSE( DevFeatureProbe::s_observerSlot.isBound() );
    SW_EXPECT_EQUAL( 1, DevFeatureProbe::s_cleanupCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, registry.getHeldTokenCount() );
}

// 붙이기가 지면 그때까지 쥔 것을 바로 풀고, 같은 등록으로 다시 붙이지 않는다.
SW_TEST_CASE( DevFeatureRegistryTest, FailedAttachReleasesAtOnce )
{
    DevFeatureProbe::reset();
    sw::DevFeatureRegistrySubsystem registry;
    registry.setEngineRunning( true );
    SW_REQUIRE_TRUE( registry.registerEntry( &kOther ) );
    SW_EXPECT_FALSE( registry.isAttached( "Other" ) );
    SW_EXPECT_EQUAL( 1, DevFeatureProbe::s_cleanupCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, registry.getAttachedCount() );
    registry.unregisterEntry( &kOther );
}

// 리로드: 옛 이미지가 떨어지면 옛 묶음이 풀리고, 새 이미지가 같은 이름으로 오르면 새 함수로 다시 붙는다. 떨어지기 전의 같은 이름은 거절한다(먼저 것을 둔다).
SW_TEST_CASE( DevFeatureRegistryTest, ReloadReattachesWithTheNewImage )
{
    DevFeatureProbe::reset();
    sw::DevFeatureRegistrySubsystem registry;
    registry.setEngineRunning( true );
    SW_REQUIRE_TRUE( registry.registerEntry( &kOldImage ) );
    SW_EXPECT_FALSE( registry.registerEntry( &kNewImage ) );
    SW_EXPECT_EQUAL( 1, DevFeatureProbe::s_lastAttached );

    registry.unregisterEntry( &kOldImage );
    SW_REQUIRE_TRUE( registry.registerEntry( &kNewImage ) );
    SW_EXPECT_EQUAL( 2, DevFeatureProbe::s_lastAttached );
    SW_EXPECT_EQUAL( 1, DevFeatureProbe::s_cleanupCount );
    SW_EXPECT_TRUE( DevFeatureProbe::s_observerSlot.isBound() );
    registry.unregisterEntry( &kNewImage );
    SW_EXPECT_EQUAL( size_t{ 0 }, registry.getAttachedCount() );
}

// 내린 뒤 기능 DLL 이 떨어지며 부른 빼기는 남은 기능을 다시 붙이지 않는다(붙이기가 찾는 서브시스템이 이미 내려갔다).
SW_TEST_CASE( DevFeatureRegistryTest, ShutdownDoesNotReattach )
{
    DevFeatureProbe::reset();
    sw::DevFeatureRegistrySubsystem registry;
    registry.setEngineRunning( true );
    SW_REQUIRE_TRUE( registry.registerEntry( &kOldImage ) );
    SW_REQUIRE_TRUE( registry.registerEntry( &kOther ) );
    registry.shutdownSubsystem();
    SW_EXPECT_FALSE( DevFeatureProbe::s_observerSlot.isBound() );
    registry.unregisterEntry( &kOther );
    SW_EXPECT_EQUAL( 1, DevFeatureProbe::s_attachCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, registry.getAttachedCount() );
    registry.unregisterEntry( &kOldImage );
}

// 엔진이 서기 전의 등록(정적 구성은 반사 초기화 중)은 적어만 두고 엔진이 선 뒤 붙인다. 엔진을 내리면 풀되 등록은 남아, 다시 서면 다시 붙는다.
SW_TEST_CASE( DevFeatureRegistryTest, AttachesOnlyWhileTheEngineRuns )
{
    DevFeatureProbe::reset();
    sw::DevFeatureRegistrySubsystem registry;
    SW_REQUIRE_TRUE( registry.registerEntry( &kOldImage ) );
    SW_EXPECT_EQUAL( 0, DevFeatureProbe::s_attachCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, registry.getAttachedCount() );

    registry.setEngineRunning( true );
    SW_EXPECT_TRUE( registry.isAttached( "Probe" ) );
    SW_EXPECT_EQUAL( uint64{ 1 }, registry.getAttachTotal() );

    registry.setEngineRunning( false );
    SW_EXPECT_FALSE( DevFeatureProbe::s_observerSlot.isBound() );
    SW_EXPECT_EQUAL( 1, DevFeatureProbe::s_cleanupCount );

    registry.setEngineRunning( true );
    SW_EXPECT_TRUE( registry.isAttached( "Probe" ) );
    SW_EXPECT_EQUAL( uint64{ 2 }, registry.getAttachTotal() );
    registry.unregisterEntry( &kOldImage );
}

namespace
{
    /** @brief 시험 칸을 한 겹 감싸는 데코레이터입니다(견본 기능 DLL 이 하는 일과 같다). */
    class ProbeLayer final : public sw::IDevFeatureProbe
    {
    public:
        explicit ProbeLayer( const sw::IDevFeatureProbe& inner )
            : _pInner{ &inner }
        {
        }
        uint32 getLayerCount() const override { return _pInner->getLayerCount() + 1; }

    private:
        const sw::IDevFeatureProbe* _pInner;
    };

    bool attachProbeLayer( sw::DevFeatureLease& lease )
    {
        sw::DevFeatureRegistrySubsystem* const pRegistry = DevFeatureProbe::s_pRegistry;
        lease.hold( pRegistry->getProbeSlot().add( SW_DELEGATE_LAMBDA( sw::DecoratorSlot<sw::IDevFeatureProbe>::MakeDelegate, []( sw::IDevFeatureProbe& inner )
        { return sw::unique_ptr<sw::IDevFeatureProbe>{ sw::make_unique<ProbeLayer>( inner ) }; } ) ) );
        return true;
    }

    const sw::DevFeatureRegistration kProbeLayer{ "ProbeLayer", &attachProbeLayer };
} // namespace

// 기능이 더한 데코레이터는 프레임 경계에서 사슬에 들고, 기능이 빠지면 바로 허물어진다.
SW_TEST_CASE( DevFeatureRegistryTest, ProbeLayerFollowsTheFeature )
{
    sw::DevFeatureRegistrySubsystem registry;
    DevFeatureProbe::s_pRegistry = &registry;
    registry.setEngineRunning( true );
    SW_REQUIRE_TRUE( registry.registerEntry( &kProbeLayer ) );
    SW_EXPECT_EQUAL( uint32{ 0 }, registry.getProbeLayerCount() );
    registry.applyAtFrameBoundary();
    SW_EXPECT_EQUAL( uint32{ 1 }, registry.getProbeLayerCount() );

    registry.unregisterEntry( &kProbeLayer );
    SW_EXPECT_EQUAL( uint32{ 0 }, registry.getProbeLayerCount() );
    registry.applyAtFrameBoundary();
    SW_EXPECT_EQUAL( uint32{ 0 }, registry.getProbeLayerCount() );
    DevFeatureProbe::s_pRegistry = nullptr;
}
