#include "pch.h"

#include "Core/Delegate/DecoratorSlot.h"
#include "Core/Delegate/DelegateSlot.h"

#include "Dev/Engine/Graphics/RHI/BindlessIndexValidationLayer.h"
#include "Dev/Tools/Feature/DevFeatureRegistrySubsystem.h"

#include "Engine/Graphics/RHI/Diagnostics/IBindlessIndexValidator.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDevFeatureRegistry )

namespace
{
    /** @brief 붙이기 함수가 쥐는 관찰자 칸과 되돌린 횟수입니다. 붙이기 함수는 함수 포인터라 상태를 파일 범위에 둔다. */
    struct DevFeatureProbe
    {
        static inline sw::DelegateSlot<sw::Delegate<void()>> s_observerSlot{};
        static inline int32                                  s_attachCount  = 0;
        static inline int32                                  s_cleanupCount = 0;
        static inline int32                                  s_lastAttached = 0; ///< 마지막으로 붙은 판(1 = 옛 이미지, 2 = 새 이미지)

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
            lease.addCleanup( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, []()
            { ++s_cleanupCount; } ) );
            return true;
        }
        static bool attachOld( sw::DevFeatureLease& lease ) { return attach( lease, 1 ); }
        static bool attachNew( sw::DevFeatureLease& lease ) { return attach( lease, 2 ); }
        static bool attachFailing( sw::DevFeatureLease& lease )
        {
            lease.addCleanup( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, []()
            { ++s_cleanupCount; } ) );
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
    SW_EXPECT_LOG( "DevFeatureRegistry.AttachFailed" );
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
    SW_EXPECT_LOG( "Registration.DuplicateName" );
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
    SW_EXPECT_LOG( "DevFeatureRegistry.AttachFailed" );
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
    /** @brief 기능이 데코레이터를 더하는 칸입니다(RHI 의 bindless 검사 칸과 같은 형식 — RHI 없이 세운다). */
    struct ValidatorSlotProbe
    {
        static inline sw::DecoratorSlot<sw::IBindlessIndexValidator>* s_pSlot = nullptr;
    };

    bool attachValidationLayer( sw::DevFeatureLease& lease )
    {
        lease.hold( ValidatorSlotProbe::s_pSlot->add( SW_DELEGATE_LAMBDA( sw::DecoratorSlot<sw::IBindlessIndexValidator>::MakeDelegate, []( sw::IBindlessIndexValidator& inner )
        { return sw::unique_ptr<sw::IBindlessIndexValidator>{ sw::make_unique<sw::BindlessIndexValidationLayer>( inner ) }; } ) ) );
        return true;
    }

    const sw::DevFeatureRegistration kValidationLayer{ "ValidationLayer", &attachValidationLayer };
} // namespace

// 기능이 더한 데코레이터는 프레임 경계에서 사슬에 들고, 기능이 빠지면 바로 허물어진다.
SW_TEST_CASE( DevFeatureRegistryTest, DecoratorFollowsTheFeature )
{
    sw::BindlessIndexValidatorBase                 base;
    sw::DecoratorSlot<sw::IBindlessIndexValidator> slot{ base };
    ValidatorSlotProbe::s_pSlot = &slot;
    sw::DevFeatureRegistrySubsystem registry;
    registry.setEngineRunning( true );
    SW_REQUIRE_TRUE( registry.registerEntry( &kValidationLayer ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, slot.getBuiltCount() );
    SW_EXPECT_TRUE( &slot.get() == &base );
    (void)slot.applyAtFrameBoundary();
    SW_EXPECT_EQUAL( size_t{ 1 }, slot.getBuiltCount() );
    SW_EXPECT_TRUE( &slot.get() != &base );

    registry.unregisterEntry( &kValidationLayer );
    SW_EXPECT_EQUAL( size_t{ 0 }, slot.getBuiltCount() );
    (void)slot.applyAtFrameBoundary();
    SW_EXPECT_EQUAL( size_t{ 0 }, slot.getBuiltCount() );
    ValidatorSlotProbe::s_pSlot = nullptr;
}

SW_TEST_FILE_END()
