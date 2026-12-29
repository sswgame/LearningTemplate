#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Delegate/DecoratorChain.h"
#include "Core/Delegate/DelegateSlot.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Rendering/Graphics/RHI/BindlessIndexValidationLayer.h"
#include "Dev/Tools/Feature/DevFeatureRegistrySubsystem.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/IBindlessIndexValidator.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestDevFeatureRegistry )
using namespace sw;

namespace
{
    /** @struct DevFeatureRegistrySubsystemTestAccess @brief `DevFeatureRegistrySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DevFeatureRegistrySubsystemTestAccess
    {
        static constexpr const utf8* kMutexField = "_mutex";
        static constexpr const utf8* kListAttachedField = "_listAttached";

        static bool isAttached( const DevFeatureRegistrySubsystem& self, string_view name )
        {
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kMutexField ) ) };
            return ContainerUtil::containsIf( test::ReflectedFieldRead::readReference<vector<DevFeatureRegistrySubsystem::Attached>>( self, kListAttachedField ), [name]( const DevFeatureRegistrySubsystem::Attached& attached )
            { return attached._bSucceeded == SW_TRUE && StringUtil::equals( attached._pRegistration->_pName, name, TextCase::IgnoreCase ); } );
        }
    };

    /** @brief 붙이기 함수가 쥐는 관찰자 칸과 되돌린 횟수입니다. 붙이기 함수는 함수 포인터라 상태를 파일 범위에 둔다. */
    struct DevFeatureTestState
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

        static bool attach( sw::DevFeatureCleanupList& cleanupList, int32 version )
        {
            ++s_attachCount;
            s_lastAttached = version;
            cleanupList.addCleanup( s_observerSlot.bind( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, []() {} ) ) );
            cleanupList.addCleanup( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, []()
            { ++s_cleanupCount; } ) );
            return true;
        }
        static bool attachOld( sw::DevFeatureCleanupList& cleanupList ) { return attach( cleanupList, 1 ); }
        static bool attachNew( sw::DevFeatureCleanupList& cleanupList ) { return attach( cleanupList, 2 ); }
        static bool attachFailing( sw::DevFeatureCleanupList& cleanupList )
        {
            cleanupList.addCleanup( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, []()
            { ++s_cleanupCount; } ) );
            return false;
        }
    };

    const sw::DevFeatureRegistration kOldImage{ "Probe", &DevFeatureTestState::attachOld };
    const sw::DevFeatureRegistration kNewImage{ "Probe", &DevFeatureTestState::attachNew };
    const sw::DevFeatureRegistration kOther{ "Other", &DevFeatureTestState::attachFailing };

    /** @brief 기능이 데코레이터를 더하는 칸입니다(RHI 의 bindless 검사 칸과 같은 형식 — RHI 없이 세운다). */
    struct ValidatorTestSlot
    {
        static inline sw::DecoratorChain<sw::IBindlessIndexValidator>* s_pSlot = nullptr;
    };

    bool attachValidationLayer( sw::DevFeatureCleanupList& cleanupList )
    {
        cleanupList.addCleanup( ValidatorTestSlot::s_pSlot->add( SW_DELEGATE_LAMBDA( sw::DecoratorChain<sw::IBindlessIndexValidator>::FactoryDelegate, []( sw::IBindlessIndexValidator& inner )
        { return sw::unique_ptr<sw::IBindlessIndexValidator>{ sw::make_unique<sw::BindlessIndexValidationLayer>( inner ) }; } ) ) );
        return true;
    }

    const sw::DevFeatureRegistration kValidationLayer{ "ValidationLayer", &attachValidationLayer };
} // namespace

// 등록하면 붙고, 구독을 놓으면(기능 DLL 이 내려가거나 매니페스트에서 빠져 올라오지 않으면) 쥔 관찰자 · 되돌릴 일이 모두 풀린다.
SW_TEST_CASE( DevFeatureRegistryTest, AttachesOnRegisterAndReleasesOnUnregister )
{
    DevFeatureTestState::reset();
    sw::DevFeatureRegistrySubsystem registry;
    registry.setEngineRunning( true );
    sw::Subscription registration = registry.subscribeEntry( &kOldImage );
    SW_REQUIRE_TRUE( registration.isActive() );
    SW_EXPECT_TRUE( DevFeatureRegistrySubsystemTestAccess::isAttached( registry, "probe" ) );
    SW_EXPECT_TRUE( DevFeatureTestState::s_observerSlot.isBound() );
    SW_EXPECT_EQUAL( size_t{ 2 }, registry.getCleanupCount() );
    registration.reset();
    SW_EXPECT_FALSE( DevFeatureRegistrySubsystemTestAccess::isAttached( registry, "Probe" ) );
    SW_EXPECT_FALSE( DevFeatureTestState::s_observerSlot.isBound() );
    SW_EXPECT_EQUAL( 1, DevFeatureTestState::s_cleanupCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, registry.getCleanupCount() );
}

// 붙이기가 지면 그때까지 쥔 것을 바로 풀고, 같은 등록으로 다시 붙이지 않는다.
SW_TEST_CASE( DevFeatureRegistryTest, FailedAttachReleasesAtOnce )
{
    DevFeatureTestState::reset();
    sw::DevFeatureRegistrySubsystem registry;
    registry.setEngineRunning( true );
    SW_EXPECT_LOG( "DevFeatureRegistry.AttachFailed" );
    const sw::Subscription registration = registry.subscribeEntry( &kOther );
    SW_REQUIRE_TRUE( registration.isActive() );
    SW_EXPECT_FALSE( DevFeatureRegistrySubsystemTestAccess::isAttached( registry, "Other" ) );
    SW_EXPECT_EQUAL( 1, DevFeatureTestState::s_cleanupCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, registry.getAttachedCount() );
}

// 리로드: 옛 이미지가 떨어지면 옛 묶음이 풀리고, 새 이미지가 같은 이름으로 오르면 새 함수로 다시 붙는다. 떨어지기 전의 같은 이름은 거절한다(먼저 것을 둔다).
// 거절된 새 이미지의 빈 구독은 놓아도 할 일이 없어 옛 이미지가 붙은 채다.
SW_TEST_CASE( DevFeatureRegistryTest, ReloadReattachesWithTheNewImage )
{
    DevFeatureTestState::reset();
    sw::DevFeatureRegistrySubsystem registry;
    registry.setEngineRunning( true );
    sw::Subscription oldRegistration = registry.subscribeEntry( &kOldImage );
    SW_REQUIRE_TRUE( oldRegistration.isActive() );
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    sw::Subscription newRegistration = registry.subscribeEntry( &kNewImage );
    SW_EXPECT_FALSE( newRegistration.isActive() );
    SW_EXPECT_EQUAL( 1, DevFeatureTestState::s_lastAttached );
    newRegistration.reset();
    SW_EXPECT_TRUE( DevFeatureRegistrySubsystemTestAccess::isAttached( registry, "Probe" ) );
    SW_EXPECT_EQUAL( 0, DevFeatureTestState::s_cleanupCount );

    oldRegistration.reset();
    newRegistration = registry.subscribeEntry( &kNewImage );
    SW_REQUIRE_TRUE( newRegistration.isActive() );
    SW_EXPECT_EQUAL( 2, DevFeatureTestState::s_lastAttached );
    SW_EXPECT_EQUAL( 1, DevFeatureTestState::s_cleanupCount );
    SW_EXPECT_TRUE( DevFeatureTestState::s_observerSlot.isBound() );
    newRegistration.reset();
    SW_EXPECT_EQUAL( size_t{ 0 }, registry.getAttachedCount() );
}

// 내린 뒤 기능 DLL 이 떨어지며 놓은 구독은 남은 기능을 다시 붙이지 않는다(붙이기가 찾는 서브시스템이 이미 내려갔다).
SW_TEST_CASE( DevFeatureRegistryTest, ShutdownDoesNotReattach )
{
    DevFeatureTestState::reset();
    sw::DevFeatureRegistrySubsystem registry;
    registry.setEngineRunning( true );
    const sw::Subscription probeRegistration = registry.subscribeEntry( &kOldImage );
    SW_REQUIRE_TRUE( probeRegistration.isActive() );
    SW_EXPECT_LOG( "DevFeatureRegistry.AttachFailed" );
    sw::Subscription otherRegistration = registry.subscribeEntry( &kOther );
    SW_REQUIRE_TRUE( otherRegistration.isActive() );
    registry.shutdownSubsystem();
    SW_EXPECT_FALSE( DevFeatureTestState::s_observerSlot.isBound() );
    otherRegistration.reset();
    SW_EXPECT_EQUAL( 1, DevFeatureTestState::s_attachCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, registry.getAttachedCount() );
}

// 엔진이 서기 전의 등록(정적 구성은 반사 초기화 중)은 적어만 두고 엔진이 선 뒤 붙인다. 엔진을 내리면 풀되 등록은 남아, 다시 서면 다시 붙는다.
SW_TEST_CASE( DevFeatureRegistryTest, AttachesOnlyWhileTheEngineRuns )
{
    DevFeatureTestState::reset();
    sw::DevFeatureRegistrySubsystem registry;
    const sw::Subscription          registration = registry.subscribeEntry( &kOldImage );
    SW_REQUIRE_TRUE( registration.isActive() );
    SW_EXPECT_EQUAL( 0, DevFeatureTestState::s_attachCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, registry.getAttachedCount() );

    registry.setEngineRunning( true );
    SW_EXPECT_TRUE( DevFeatureRegistrySubsystemTestAccess::isAttached( registry, "Probe" ) );
    SW_EXPECT_EQUAL( uint64{ 1 }, registry.getAttachTotal() );

    registry.setEngineRunning( false );
    SW_EXPECT_FALSE( DevFeatureTestState::s_observerSlot.isBound() );
    SW_EXPECT_EQUAL( 1, DevFeatureTestState::s_cleanupCount );

    registry.setEngineRunning( true );
    SW_EXPECT_TRUE( DevFeatureRegistrySubsystemTestAccess::isAttached( registry, "Probe" ) );
    SW_EXPECT_EQUAL( uint64{ 2 }, registry.getAttachTotal() );
}

// 기능이 더한 데코레이터는 프레임 경계에서 사슬에 들고, 기능이 빠지면 바로 허물어진다.
SW_TEST_CASE( DevFeatureRegistryTest, DecoratorFollowsTheFeature )
{
    sw::BindlessIndexValidatorBase                 base;
    sw::DecoratorChain<sw::IBindlessIndexValidator> slot{ base };
    ValidatorTestSlot::s_pSlot = &slot;
    sw::DevFeatureRegistrySubsystem registry;
    registry.setEngineRunning( true );
    sw::Subscription registration = registry.subscribeEntry( &kValidationLayer );
    SW_REQUIRE_TRUE( registration.isActive() );
    SW_EXPECT_EQUAL( size_t{ 0 }, slot.getBuiltCount() );
    SW_EXPECT_TRUE( &slot.get() == &base );
    (void)slot.applyAtFrameBoundary();
    SW_EXPECT_EQUAL( size_t{ 1 }, slot.getBuiltCount() );
    SW_EXPECT_TRUE( &slot.get() != &base );

    registration.reset();
    SW_EXPECT_EQUAL( size_t{ 0 }, slot.getBuiltCount() );
    (void)slot.applyAtFrameBoundary();
    SW_EXPECT_EQUAL( size_t{ 0 }, slot.getBuiltCount() );
    ValidatorTestSlot::s_pSlot = nullptr;
}

SW_TEST_FILE_END()
