// ModuleRegistrarHeadsTest — 같은 등록자 머리로 올리고 걷고 다시 올리기. 게임 호스트 루프가 인스턴스를 부수며 걷은 뒤 같은 이미지로 다시 세우는 길이다(`ModuleLibrary::registerTypes`).
#include "pch.h"

#include "Core/Registry/ModuleObjectRegistrar.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"
#include "Engine/Module/ModuleRegistrarHeads.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"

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
            static constexpr const utf8* kSubsystemName      = "ModuleRegistrarHeadsTestProbe";

            SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
            void                shutdownSubsystem() override {}
            const utf8*         getSubsystemName() const override { return kSubsystemName; }
        };

        /** @brief 초기화가 지는 모듈 서브시스템입니다. */
        class FailingSubsystem final : public Subsystem
        {
        public:
            static constexpr MemoryTag   kSubsystemMemoryTag = MemoryTag::EngineMisc;
            static constexpr const utf8* kSubsystemName      = "ModuleRegistrarHeadsTestFailing";

            SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Failed; }
            void                shutdownSubsystem() override {}
            const utf8*         getSubsystemName() const override { return kSubsystemName; }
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
    SW_REQUIRE_TRUE( engine::verifyModuleRegistrars( Util::kModuleName, heads ) );

    SW_REQUIRE_TRUE( engine::registerModuleTypes( Util::kModuleName, heads ) );
    SW_EXPECT_EQUAL( 1, objectRegistrar._attachCount );
    SW_EXPECT_TRUE( Util::isProbeMounted( *pHost ) );

    engine::unregisterModuleTypes( Util::kModuleName );
    SW_EXPECT_EQUAL( 1, objectRegistrar._detachCount );
    SW_EXPECT_FALSE( Util::isProbeMounted( *pHost ) );

    SW_REQUIRE_TRUE( engine::registerModuleTypes( Util::kModuleName, heads ) );
    SW_EXPECT_EQUAL( 2, objectRegistrar._attachCount );
    SW_EXPECT_TRUE( Util::isProbeMounted( *pHost ) );

    engine::unregisterModuleTypes( Util::kModuleName ); // 엔진 상태를 처음대로 둔다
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
    SW_EXPECT_FALSE( engine::registerModuleTypes( Util::kModuleName, heads ) );
    SW_EXPECT_EQUAL( 0, objectRegistrar._attachCount );
    SW_EXPECT_FALSE( Util::isProbeMounted( *pHost ) );
}
