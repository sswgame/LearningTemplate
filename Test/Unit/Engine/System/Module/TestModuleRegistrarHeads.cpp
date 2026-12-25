// ModuleRegistrarHeadsTest — 같은 등록자 머리로 올리고 걷고 다시 올리기. 게임 호스트 루프가 인스턴스를 부수며 걷은 뒤 같은 이미지로 다시 세우는 길이다(`ModuleLibrary::registerTypes`).
#include "pch.h"

#include "Core/Registry/ModuleObjectRegistrar.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"
#include "Engine/System/Module/ModuleRegistrarHeads.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestModuleRegistrarHeads )

using namespace sw;

namespace
{
    struct ModuleRegistrarHeadsTestUtil
    {
        static constexpr const utf8* kModuleName = "ModuleRegistrarHeadsTestModule";

        /** @brief 모듈 서브시스템으로 서는 빈 서브시스템입니다. 섰는지는 모듈 창구로 찾아 본다. */
        class ProbeSubsystem final : public Subsystem
        {
        public:
            static constexpr MemoryTag   kSubsystemMemoryTag = MemoryTag::EngineMisc;
            SW_SUBSYSTEM_NAME( "ModuleRegistrarHeadsTestProbe" );

        };

        /** @brief 초기화가 지는 모듈 서브시스템입니다. */
        class FailingSubsystem final : public Subsystem
        {
        public:
            static constexpr MemoryTag   kSubsystemMemoryTag = MemoryTag::EngineMisc;
            SW_SUBSYSTEM_NAME( "ModuleRegistrarHeadsTestFailing" );

            SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Failed; }
        };

        /** @brief 붙이고 뗀 횟수를 세는 등록 줄입니다. */
        class CountingObjectRegistrar final : public ModuleObjectRegistrar
        {
        public:
            int32 _attachCount{ 0 };
            int32 _detachCount{ 0 };

            void attach( const ISubsystemLocator& /*scope*/ ) override { ++_attachCount; }
            void detach( const ISubsystemLocator& /*scope*/ ) override { ++_detachCount; }
        };

        /**
         * @brief 링크 목록 두 개를 비운 채로 지역 등록자를 만들게 하고, 끝나면 되돌립니다.
         * @details 비우지 않으면 지역 등록자의 다음 칸이 목록에 남은 남의 등록자(테스트 실행 파일 이미지)를 가리켜, 걷기가 그것까지 붙인다.
         */
        struct HeadGuard
        {
            RegistrationChain<ModuleObjectRegistrar>&    _objectChain{ ModuleObjectRegistrar::getChain() };
            RegistrationChain<ModuleSubsystemRegistrar>& _subsystemChain{ ModuleSubsystemRegistrar::getChain() };
            ModuleObjectRegistrar*                       _pSavedObject{ _objectChain.getHead() };
            ModuleSubsystemRegistrar*                    _pSavedSubsystem{ _subsystemChain.getHead() };

            HeadGuard()
            {
                _objectChain.resetHead( nullptr );
                _subsystemChain.resetHead( nullptr );
            }
            ~HeadGuard()
            {
                _objectChain.resetHead( _pSavedObject );
                _subsystemChain.resetHead( _pSavedSubsystem );
            }
        };

        /** @brief 테스트 모듈의 서브시스템이 모듈 창구에 보이면 true 입니다. */
        static bool isProbeMounted( const ModuleRegistrationHostSubsystem& host )
        {
            return host.getMountedLocator().findInScope( Hash::computeTypeKey<ProbeSubsystem>() ) != nullptr;
        }

        /** @brief 테스트 모듈의 단계 알림을 받은 차례대로 적습니다. 단계마다 구독 하나를 든다. */
        class PhaseRecorder
        {
        public:
            vector<ModulePhase> _listPhase{};
            Subscription        _arrSubscription[static_cast<uint32>( ModulePhase::Count )]{};

            void subscribeAll( ModuleRegistrationHostSubsystem& host )
            {
                using PhaseDelegate = ModuleRegistrationHostSubsystem::ModulePhaseDelegate;
                _arrSubscription[static_cast<uint32>( ModulePhase::TypesRegistered )] =
                    host.subscribeModulePhase( ModulePhase::TypesRegistered, SW_DELEGATE_METHOD( PhaseDelegate, &PhaseRecorder::onTypesRegistered, this ) );
                _arrSubscription[static_cast<uint32>( ModulePhase::Unloading )] = host.subscribeModulePhase( ModulePhase::Unloading, SW_DELEGATE_METHOD( PhaseDelegate, &PhaseRecorder::onUnloading, this ) );
                _arrSubscription[static_cast<uint32>( ModulePhase::ObjectsDetached )] =
                    host.subscribeModulePhase( ModulePhase::ObjectsDetached, SW_DELEGATE_METHOD( PhaseDelegate, &PhaseRecorder::onObjectsDetached, this ) );
                _arrSubscription[static_cast<uint32>( ModulePhase::ImagesChanged )] =
                    host.subscribeModulePhase( ModulePhase::ImagesChanged, SW_DELEGATE_METHOD( PhaseDelegate, &PhaseRecorder::onImagesChanged, this ) );
            }

            /** @brief 적은 차례가 @p arrExpected 와 같으면 true 입니다. */
            template <size_t kCount>
            bool matches( const ModulePhase ( &arrExpected )[kCount] ) const
            {
                if ( _listPhase.size() != kCount )
                    return false;
                for ( size_t index = 0; index < kCount; ++index )
                {
                    if ( _listPhase[index] != arrExpected[index] )
                        return false;
                }
                return true;
            }

        private:
            void record( ModulePhase phase, string_view moduleName )
            {
                if ( moduleName == string_view{ kModuleName } )
                    _listPhase.push_back( phase );
            }
            void onTypesRegistered( string_view moduleName ) { record( ModulePhase::TypesRegistered, moduleName ); }
            void onUnloading( string_view moduleName ) { record( ModulePhase::Unloading, moduleName ); }
            void onObjectsDetached( string_view moduleName ) { record( ModulePhase::ObjectsDetached, moduleName ); }
            void onImagesChanged( string_view moduleName ) { record( ModulePhase::ImagesChanged, moduleName ); }
        };
    };
} // namespace

/** @brief [ModuleRegistrarHeadsTest] 걷은 뒤 같은 머리로 다시 올리면 모듈 서브시스템과 등록 줄이 다시 붙는다. 걷기는 둘 다 뗀다 */
SW_TEST_CASE( ModuleRegistrarHeadsTest, ReRegisterAfterUnregisterRemountsSubsystemsAndObjects )
{
    using Util                                   = ModuleRegistrarHeadsTestUtil;
    ModuleRegistrationHostSubsystem* const pHost = engine::findSubsystem<ModuleRegistrationHostSubsystem>();
    SW_REQUIRE_TRUE( pHost != nullptr );
    SW_REQUIRE_TRUE( engine::findSubsystem<SceneSubsystem>() != nullptr ); // 올리기 · 걷기가 진행 중인 씬 로드를 기다린다

    Util::HeadGuard                                                         guard;
    Util::CountingObjectRegistrar                                           objectRegistrar;
    ModuleSubsystemRegistration<Util::ProbeSubsystem, Util::ProbeSubsystem> subsystemRegistrar{ ModuleSubsystemScope::Engine }; // 머리 칸이 비 const 다

    engine::ModuleRegistrarHeads heads;
    heads._pObject    = &objectRegistrar;
    heads._pSubsystem = &subsystemRegistrar;
    SW_REQUIRE_TRUE( engine::ModuleRegistrationUtil::verifyModuleRegistrars( Util::kModuleName, heads ) );

    SW_REQUIRE_TRUE( engine::ModuleRegistrationUtil::registerModuleTypes( Util::kModuleName, heads ) );
    SW_EXPECT_EQUAL( 1, objectRegistrar._attachCount );
    SW_EXPECT_TRUE( Util::isProbeMounted( *pHost ) );

    engine::ModuleRegistrationUtil::unregisterModuleTypes( Util::kModuleName );
    SW_EXPECT_EQUAL( 1, objectRegistrar._detachCount );
    SW_EXPECT_FALSE( Util::isProbeMounted( *pHost ) );

    SW_REQUIRE_TRUE( engine::ModuleRegistrationUtil::registerModuleTypes( Util::kModuleName, heads ) );
    SW_EXPECT_EQUAL( 2, objectRegistrar._attachCount );
    SW_EXPECT_TRUE( Util::isProbeMounted( *pHost ) );

    engine::ModuleRegistrationUtil::unregisterModuleTypes( Util::kModuleName ); // 엔진 상태를 처음대로 둔다
    SW_EXPECT_EQUAL( 2, objectRegistrar._detachCount );
    SW_EXPECT_FALSE( Util::isProbeMounted( *pHost ) );
}

/**
 * @brief [ModuleRegistrarHeadsTest] 엔진 범위 서브시스템이 서지 못하면 올리기가 false 이고, 먼저 선 프로세스 범위 서브시스템까지 걷어 반쯤 오른 모듈이 남지 않는다
 * @details 음성 대조: 실패를 버리면 true 가 나오고 등록 줄이 붙으며 프로세스 범위의 서브시스템이 남는다.
 */
SW_TEST_CASE( ModuleRegistrarHeadsTest, FailedSubsystemMountRollsBackTheModule )
{
    using Util                                   = ModuleRegistrarHeadsTestUtil;
    ModuleRegistrationHostSubsystem* const pHost = engine::findSubsystem<ModuleRegistrationHostSubsystem>();
    SW_REQUIRE_TRUE( pHost != nullptr );
    SW_REQUIRE_TRUE( engine::findSubsystem<SceneSubsystem>() != nullptr );

    Util::HeadGuard                                                             guard;
    Util::CountingObjectRegistrar                                               objectRegistrar;
    ModuleSubsystemRegistration<Util::ProbeSubsystem, Util::ProbeSubsystem>     probeRegistrar{ ModuleSubsystemScope::Process };
    ModuleSubsystemRegistration<Util::FailingSubsystem, Util::FailingSubsystem> failingRegistrar{ ModuleSubsystemScope::Engine }; // 사슬 머리 — 다음 칸이 위의 탐침이다

    engine::ModuleRegistrarHeads heads;
    heads._pObject    = &objectRegistrar;
    heads._pSubsystem = &failingRegistrar;
    SW_REQUIRE_TRUE( failingRegistrar.getNext() == &probeRegistrar );

    SW_EXPECT_LOG( "ModuleRegistrationHostSubsystem.ModuleSubsystemsFailed" );
    SW_EXPECT_FALSE( engine::ModuleRegistrationUtil::registerModuleTypes( Util::kModuleName, heads ) );
    SW_EXPECT_EQUAL( 0, objectRegistrar._attachCount );
    SW_EXPECT_FALSE( Util::isProbeMounted( *pHost ) );
}

/**
 * @brief [ModuleRegistrarHeadsTest] 올리기는 타입 오름 → 이미지 바뀜, 내리기는 내림 → 등록 줄 떼기(차례 하나) → 이미지 바뀜 차례로 단계를 알리고, 놓은 구독은 더 받지 않는다
 * @details 음성 대조: 내림 알림을 줄 떼기 뒤로 옮기거나 한 단계를 다른 단계로 보내면 차례가 어긋난다.
 */
SW_TEST_CASE( ModuleRegistrarHeadsTest, PhasesArePublishedInOrderAndStopAfterReset )
{
    using Util                                   = ModuleRegistrarHeadsTestUtil;
    ModuleRegistrationHostSubsystem* const pHost = engine::findSubsystem<ModuleRegistrationHostSubsystem>();
    SW_REQUIRE_TRUE( pHost != nullptr );
    SW_REQUIRE_TRUE( engine::findSubsystem<SceneSubsystem>() != nullptr );

    Util::HeadGuard               guard;
    Util::CountingObjectRegistrar objectRegistrar; // 붙는 차례 AfterSubsystems · 떼는 차례 0 — 내릴 때 줄 떼기 알림이 한 번이다
    Util::PhaseRecorder           recorder;
    recorder.subscribeAll( *pHost );

    engine::ModuleRegistrarHeads heads;
    heads._pObject = &objectRegistrar;

    SW_REQUIRE_TRUE( engine::ModuleRegistrationUtil::registerModuleTypes( Util::kModuleName, heads ) );
    engine::ModuleRegistrationUtil::unregisterModuleTypes( Util::kModuleName );
    const ModulePhase kArrFullCycle[] = { ModulePhase::TypesRegistered, ModulePhase::ImagesChanged, ModulePhase::Unloading, ModulePhase::ObjectsDetached, ModulePhase::ImagesChanged };
    SW_EXPECT_TRUE( recorder.matches( kArrFullCycle ) );

    recorder._listPhase.clear();
    recorder._arrSubscription[static_cast<uint32>( ModulePhase::Unloading )].reset();
    SW_REQUIRE_TRUE( engine::ModuleRegistrationUtil::registerModuleTypes( Util::kModuleName, heads ) );
    engine::ModuleRegistrationUtil::unregisterModuleTypes( Util::kModuleName ); // 엔진 상태를 처음대로 둔다
    const ModulePhase kArrWithoutUnloading[] = { ModulePhase::TypesRegistered, ModulePhase::ImagesChanged, ModulePhase::ObjectsDetached, ModulePhase::ImagesChanged };
    SW_EXPECT_TRUE( recorder.matches( kArrWithoutUnloading ) );
}

SW_TEST_FILE_END()
