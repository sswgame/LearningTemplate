// ModuleAutoRegisterHeadsTest — 같은 등록자 머리로 올리고 걷고 다시 올리기. 게임 호스트 루프가 인스턴스를 부수며 걷은 뒤 같은 이미지로 다시 세우는 길이다(`ModuleLibrary::registerTypes`).
#include "pch.h"

#include "Core/Registry/ModuleObjectAutoRegister.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/System/Module/ModuleAutoRegisterHeads.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Registry/ScopedChainHead.h"

SW_TEST_FILE_BEGIN( TestModuleAutoRegisterHeads )

using namespace sw;

namespace
{
    struct ModuleAutoRegisterHeadsTestUtil
    {
        static constexpr const utf8* kModuleName = "ModuleAutoRegisterHeadsTestModule";

        /** @brief 모듈 서브시스템으로 서는 빈 서브시스템입니다. 섰는지는 모듈 창구로 찾아 본다. */
        class ModuleTestSubsystem final : public Subsystem
        {
        public:
            SW_SUBSYSTEM_NAME( "ModuleAutoRegisterHeadsTest", MemoryTag::EngineMisc );

        };

        /** @brief 초기화가 지는 모듈 서브시스템입니다. */
        class FailingSubsystem final : public Subsystem
        {
        public:
            SW_SUBSYSTEM_NAME( "ModuleAutoRegisterHeadsTestFailing", MemoryTag::EngineMisc );

            SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Failed; }
        };

        /** @brief 클라이언트에서만 도는 모듈 서브시스템입니다. */
        class ClientOnlyModuleSubsystem final : public Subsystem
        {
        public:
            static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient;

            SW_SUBSYSTEM_NAME( "ModuleAutoRegisterHeadsTestClientOnly", MemoryTag::EngineMisc );
        };

        /** @brief 붙이고 뗀 횟수를 세는 등록 줄입니다. */
        class CountingObjectAutoRegister final : public ModuleObjectAutoRegister
        {
        public:
            int32 _attachCount{ 0 };
            int32 _detachCount{ 0 };

            void attach( const ISubsystemLocator& /*scope*/ ) override { ++_attachCount; }
            void detach( const ISubsystemLocator& /*scope*/ ) override { ++_detachCount; }
        };

        /** @brief 붙고 떨어질 때 제 글자를 적는 등록 줄입니다(붙기는 `+`, 떼기는 `-`). 붙는 단계와 떼는 차례를 받는다. */
        class OrderedObjectAutoRegister final : public ModuleObjectAutoRegister
        {
        public:
            OrderedObjectAutoRegister( string& outLog, utf8 letter, AttachStage stage, uint32 detachPass )
                : _log{ outLog }
                , _stage{ stage }
                , _detachPass{ detachPass }
                , _letter{ letter }
            {
            }

            void attach( const ISubsystemLocator& /*scope*/ ) override
            {
                _log += '+';
                _log += _letter;
            }
            void detach( const ISubsystemLocator& /*scope*/ ) override
            {
                _log += '-';
                _log += _letter;
            }
            uint32      getDetachPass() const override { return _detachPass; }
            AttachStage getAttachStage() const override { return _stage; }

        private:
            string&     _log;
            AttachStage _stage;
            uint32      _detachPass;
            utf8        _letter;
        };

        /** @brief 떼기 차례가 끝난 알림을 같은 글에 `|` 로 적습니다. */
        struct DetachRecorder
        {
            string& _log;

            void onObjectsDetached( string_view moduleName )
            {
                if ( moduleName == string_view{ kModuleName } )
                    _log += '|';
            }
        };

        /**
         * @brief 링크 목록 두 개를 비운 채로 지역 등록자를 만들게 하고, 끝나면 되돌립니다.
         * @details 비우지 않으면 지역 등록자의 다음 칸이 목록에 남은 남의 등록자(테스트 실행 파일 이미지)를 가리켜, 걷기가 그것까지 붙인다.
         */
        struct HeadGuard
        {
            test::ScopedChainHead<ModuleObjectAutoRegister>    _objectHead{ ModuleObjectAutoRegister::getChain() };
            test::ScopedChainHead<ModuleSubsystemAutoRegister> _subsystemHead{ ModuleSubsystemAutoRegister::getChain() };

            HeadGuard()
            {
                ModuleObjectAutoRegister::getChain().resetHead( nullptr );
                ModuleSubsystemAutoRegister::getChain().resetHead( nullptr );
            }
        };

        /** @brief 테스트 모듈의 서브시스템이 모듈 창구에 보이면 true 입니다. */
        static bool isTestSubsystemMounted( const ModuleRegistrationHostSubsystem& host )
        {
            return host.getMountedLocator().findInScope( Hash::computeTypeKey<ModuleTestSubsystem>() ) != nullptr;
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

/** @brief [ModuleAutoRegisterHeadsTest] 걷은 뒤 같은 머리로 다시 올리면 모듈 서브시스템과 등록 줄이 다시 붙는다. 걷기는 둘 다 뗀다 */
SW_TEST_CASE( ModuleAutoRegisterHeadsTest, ReRegisterAfterUnregisterRemountsSubsystemsAndObjects )
{
    using Util                                   = ModuleAutoRegisterHeadsTestUtil;
    ModuleRegistrationHostSubsystem* const pHost = engine::EngineScopeUtil::findSubsystem<ModuleRegistrationHostSubsystem>();
    SW_REQUIRE_TRUE( pHost != nullptr );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::findSubsystem<SceneSubsystem>() != nullptr ); // 올리기 · 걷기가 진행 중인 씬 로드를 기다린다

    Util::HeadGuard                                                         guard;
    Util::CountingObjectAutoRegister                                           objectAutoRegister;
    ModuleSubsystemRegistration<Util::ModuleTestSubsystem, Util::ModuleTestSubsystem> subsystemAutoRegister{ ModuleSubsystemScope::Engine }; // 머리 칸이 비 const 다

    engine::ModuleAutoRegisterHeads heads;
    heads._pObject    = &objectAutoRegister;
    heads._pSubsystem = &subsystemAutoRegister;
    const string buildIDBefore = ModuleRegistrationHostSubsystem::findThisBuildIDText();

    SW_REQUIRE_TRUE( engine::ModuleRegistrationUtil::registerModuleTypes( Util::kModuleName, heads ) );
    SW_EXPECT_EQUAL( 1, objectAutoRegister._attachCount );
    SW_EXPECT_TRUE( Util::isTestSubsystemMounted( *pHost ) );
    SW_EXPECT_TRUE( ModuleRegistrationHostSubsystem::findThisBuildIDText().empty() ); // 등록 줄이 스택에 있어 어느 이미지에도 없다

    engine::ModuleRegistrationUtil::unregisterModuleTypes( Util::kModuleName );
    SW_EXPECT_EQUAL( 1, objectAutoRegister._detachCount );
    SW_EXPECT_FALSE( Util::isTestSubsystemMounted( *pHost ) );

    SW_REQUIRE_TRUE( engine::ModuleRegistrationUtil::registerModuleTypes( Util::kModuleName, heads ) );
    SW_EXPECT_EQUAL( 2, objectAutoRegister._attachCount );
    SW_EXPECT_TRUE( Util::isTestSubsystemMounted( *pHost ) );

    engine::ModuleRegistrationUtil::unregisterModuleTypes( Util::kModuleName ); // 엔진 상태를 처음대로 둔다
    SW_EXPECT_EQUAL( buildIDBefore, ModuleRegistrationHostSubsystem::findThisBuildIDText() ); // 내린 모듈의 이미지 열쇠를 캐시가 남기지 않는다
    SW_EXPECT_EQUAL( 2, objectAutoRegister._detachCount );
    SW_EXPECT_FALSE( Util::isTestSubsystemMounted( *pHost ) );
}

/**
 * @brief [ModuleAutoRegisterHeadsTest] 엔진 범위 서브시스템이 서지 못하면 올리기가 false 이고, 먼저 선 프로세스 범위 서브시스템까지 걷어 반쯤 오른 모듈이 남지 않는다
 * @details 음성 대조: 실패를 버리면 true 가 나오고 등록 줄이 붙으며 프로세스 범위의 서브시스템이 남는다.
 */
SW_TEST_CASE( ModuleAutoRegisterHeadsTest, FailedSubsystemMountRollsBackTheModule )
{
    using Util                                   = ModuleAutoRegisterHeadsTestUtil;
    ModuleRegistrationHostSubsystem* const pHost = engine::EngineScopeUtil::findSubsystem<ModuleRegistrationHostSubsystem>();
    SW_REQUIRE_TRUE( pHost != nullptr );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::findSubsystem<SceneSubsystem>() != nullptr );

    Util::HeadGuard                                                             guard;
    Util::CountingObjectAutoRegister                                               objectAutoRegister;
    ModuleSubsystemRegistration<Util::ModuleTestSubsystem, Util::ModuleTestSubsystem>     processAutoRegister{ ModuleSubsystemScope::Process };
    ModuleSubsystemRegistration<Util::FailingSubsystem, Util::FailingSubsystem> failingAutoRegister{ ModuleSubsystemScope::Engine }; // 사슬 머리 — 다음 칸이 위의 탐침이다

    engine::ModuleAutoRegisterHeads heads;
    heads._pObject    = &objectAutoRegister;
    heads._pSubsystem = &failingAutoRegister;
    SW_REQUIRE_TRUE( failingAutoRegister.getNext() == &processAutoRegister );

    SW_EXPECT_LOG( "ModuleRegistrationHostSubsystem.ModuleSubsystemsFailed" );
    SW_EXPECT_FALSE( engine::ModuleRegistrationUtil::registerModuleTypes( Util::kModuleName, heads ) );
    SW_EXPECT_EQUAL( 0, objectAutoRegister._attachCount );
    SW_EXPECT_FALSE( Util::isTestSubsystemMounted( *pHost ) );
}

/**
 * @brief [ModuleAutoRegisterHeadsTest] 이 호스트에서 돌지 않는 모듈 서브시스템은 만들지 않는다 — 초기화하지 않은 객체가 공개한 타입으로 찾히지 않는다
 * @details 결함: 엔진 등록은 호스트로 걸렀지만 모듈 등록은 객체를 만들어 공개한 채 초기화만 걸렀다.
 */
SW_TEST_CASE( ModuleAutoRegisterHeadsTest, SubsystemOfAnotherHostIsNotPublished )
{
    using Util = ModuleAutoRegisterHeadsTestUtil;
    Util::HeadGuard                                                                               guard;
    const ModuleSubsystemRegistration<Util::ClientOnlyModuleSubsystem, Util::ClientOnlyModuleSubsystem> autoRegister{ ModuleSubsystemScope::Engine };
    for ( const SubsystemHostMask hostMask : { EngineSubsystemHost::kServer, EngineSubsystemHost::kClient } )
    {
        SubsystemCollection             processScope;
        SubsystemCollection             engineScope{ &processScope };
        ModuleRegistrationHostSubsystem host{ processScope, engineScope, hostMask };
        SW_EXPECT_TRUE( host.mountModule( Util::kModuleName, &autoRegister ) );
        const bool bFound = host.getMountedLocator().findInScope( Hash::computeTypeKey<Util::ClientOnlyModuleSubsystem>() ) != nullptr;
        SW_EXPECT_EQUAL( hostMask == EngineSubsystemHost::kClient, bFound );
        host.unmountModule( Util::kModuleName );
    }
}

/**
 * @brief [ModuleAutoRegisterHeadsTest] 내리지 않고 다시 올리면 거절하고 앞 이미지의 서브시스템이 남는다. 내린 뒤에는 새 이미지의 것이 선다
 * @details 핫 리로드는 앞 이미지를 내린 뒤에 새 이미지를 올린다. 음성 대조: 덮어 올리면 새 서브시스템의 올림이 앞 서브시스템의 내림보다 먼저 돈다.
 */
SW_TEST_CASE( ModuleAutoRegisterHeadsTest, SecondMountWithoutUnmountIsRefused )
{
    using Util = ModuleAutoRegisterHeadsTestUtil;
    Util::HeadGuard                                                                                     guard;
    const ModuleSubsystemRegistration<Util::ModuleTestSubsystem, Util::ModuleTestSubsystem>             oldImage{ ModuleSubsystemScope::Engine };
    ModuleSubsystemAutoRegister::getChain().resetHead( nullptr ); // 새 이미지의 사슬은 앞 이미지의 등록자를 잇지 않는다
    const ModuleSubsystemRegistration<Util::ClientOnlyModuleSubsystem, Util::ClientOnlyModuleSubsystem> newImage{ ModuleSubsystemScope::Engine };
    SubsystemCollection             processScope;
    SubsystemCollection             engineScope{ &processScope };
    ModuleRegistrationHostSubsystem host{ processScope, engineScope, EngineSubsystemHost::kClient };
    SW_EXPECT_TRUE( host.mountModule( Util::kModuleName, &oldImage ) );
    SW_EXPECT_LOG( "ModuleRegistrationHostSubsystem.ModuleMountedSubsystemsAgain" );
    SW_EXPECT_FALSE( host.mountModule( Util::kModuleName, &newImage ) );
    SW_EXPECT_TRUE( Util::isTestSubsystemMounted( host ) );

    host.unmountModule( Util::kModuleName );
    SW_EXPECT_TRUE( host.mountModule( Util::kModuleName, &newImage ) );
    SW_EXPECT_FALSE( Util::isTestSubsystemMounted( host ) );
    SW_EXPECT_TRUE( host.getMountedLocator().findInScope( Hash::computeTypeKey<Util::ClientOnlyModuleSubsystem>() ) != nullptr );
    host.unmountModule( Util::kModuleName );
}

/**
 * @brief [ModuleAutoRegisterHeadsTest] 올리기는 타입 오름 → 이미지 바뀜, 내리기는 내림 → 등록 줄 떼기(차례 하나) → 이미지 바뀜 차례로 단계를 알리고, 놓은 구독은 더 받지 않는다
 * @details 음성 대조: 내림 알림을 줄 떼기 뒤로 옮기거나 한 단계를 다른 단계로 보내면 차례가 어긋난다.
 */
SW_TEST_CASE( ModuleAutoRegisterHeadsTest, PhasesArePublishedInOrderAndStopAfterReset )
{
    using Util                                   = ModuleAutoRegisterHeadsTestUtil;
    ModuleRegistrationHostSubsystem* const pHost = engine::EngineScopeUtil::findSubsystem<ModuleRegistrationHostSubsystem>();
    SW_REQUIRE_TRUE( pHost != nullptr );
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::findSubsystem<SceneSubsystem>() != nullptr );

    Util::HeadGuard               guard;
    Util::CountingObjectAutoRegister objectAutoRegister; // 붙는 차례 AfterSubsystems · 떼는 차례 0 — 내릴 때 줄 떼기 알림이 한 번이다
    Util::PhaseRecorder           recorder;
    recorder.subscribeAll( *pHost );

    engine::ModuleAutoRegisterHeads heads;
    heads._pObject = &objectAutoRegister;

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

/**
 * @brief [ModuleAutoRegisterHeadsTest] 등록 줄은 만든 순서로 붙고, 단계마다 떼는 차례가 작은 것부터 · 같은 차례 안은 붙인 역순으로 떨어지며, 차례가 끝날 때마다 알린다
 * @details 핫 리로드가 기대는 차례다. 음성 대조: 떼기를 붙인 순서로 돌리거나 차례를 무시하면 글이 달라진다. 빈 차례(1)도 알린다.
 */
SW_TEST_CASE( ModuleAutoRegisterHeadsTest, ObjectsDetachByPassInReverseAttachOrder )
{
    using Util  = ModuleAutoRegisterHeadsTestUtil;
    using Stage = ModuleObjectAutoRegister::AttachStage;
    Util::HeadGuard                 guard;
    string                          log;
    Util::OrderedObjectAutoRegister first{ log, 'A', Stage::AfterSubsystems, 2 };
    Util::OrderedObjectAutoRegister early{ log, 'T', Stage::BeforeTypes, 0 };
    Util::OrderedObjectAutoRegister second{ log, 'B', Stage::AfterSubsystems, 0 };
    Util::OrderedObjectAutoRegister third{ log, 'C', Stage::AfterSubsystems, 0 };
    Util::OrderedObjectAutoRegister last{ log, 'D', Stage::AfterSubsystems, 2 }; // 사슬 머리

    SubsystemCollection             processScope;
    SubsystemCollection             engineScope{ &processScope };
    ModuleRegistrationHostSubsystem host{ processScope, engineScope, EngineSubsystemHost::kClient };
    Util::DetachRecorder            recorder{ log };
    using PhaseDelegate             = ModuleRegistrationHostSubsystem::ModulePhaseDelegate;
    const Subscription subscription = host.subscribeModulePhase( ModulePhase::ObjectsDetached, SW_DELEGATE_METHOD( PhaseDelegate, &Util::DetachRecorder::onObjectsDetached, &recorder ) );

    host.attachObjects( Util::kModuleName, &last, Stage::BeforeTypes );
    host.attachObjects( Util::kModuleName, &last, Stage::AfterSubsystems );
    SW_EXPECT_EQUAL( string( "+T+A+B+C+D" ), log );

    log.clear();
    host.detachObjects( Util::kModuleName, Stage::AfterSubsystems );
    SW_EXPECT_EQUAL( string( "-C-B||-D-A|" ), log );
    host.detachObjects( Util::kModuleName, Stage::AfterSubsystems ); // 이미 뗀 단계 — 떼지도 알리지도 않는다
    SW_EXPECT_EQUAL( string( "-C-B||-D-A|" ), log );

    log.clear();
    host.detachObjects( Util::kModuleName, Stage::BeforeTypes );
    SW_EXPECT_EQUAL( string( "-T|" ), log );
    host.detachObjects( Util::kModuleName, Stage::BeforeTypes ); // 남은 것이 없는 모듈
    SW_EXPECT_EQUAL( string( "-T|" ), log );
}

SW_TEST_FILE_END()
