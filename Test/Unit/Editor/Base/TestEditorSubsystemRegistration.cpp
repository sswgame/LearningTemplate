// EditorSubsystemRegistrationTest — 등록 줄(`SW_EDITOR_SUBSYSTEM`)이 고른 모듈의 서브시스템만 범위에 넣고, 공장이 받은 서브시스템을 두 번 만들지 않으며, 매단 확장 범위의 것도 에디터 범위에서 찾고 되돌리고 화면 깨우기를 묻는다.
#include "pch.h"

#include "Editor/Base/EditorSubsystemRegistration.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Registry/ScopedChainHead.h"

SW_TEST_FILE_BEGIN( TestEditorSubsystemRegistration )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 되돌리기를 센 차례를 적는 서브시스템입니다. */
    class RegistrationFirstTestSubsystem final : public EditorSubsystem
    {
    public:
        uint32 _resetCount{ 0 };
        bool   _bFrameJob{ false };

        SW_SUBSYSTEM_NAME( "RegistrationFirstTestSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override { ++_resetCount; }
        bool hasPendingFrameJob() const override { return _bFrameJob; }
    };

    /** @brief 공장이 `RegistrationFirstTestSubsystem` 을 받아 만드는 서브시스템입니다. 이름이 앞이라 줄은 먼저 읽힌다. */
    class RegistrationDependentTestSubsystem final : public EditorSubsystem
    {
    public:
        RegistrationFirstTestSubsystem& _first;

        SW_SUBSYSTEM_NAME( "RegistrationDependentTestSubsystem", MemoryTag::Editor );
        explicit RegistrationDependentTestSubsystem( RegistrationFirstTestSubsystem& first )
            : _first{ first }
        {
        }
        void resetToFreshEditor() override {}
    };

    constexpr const utf8* kRegistrationModuleName = "ZzTestEditorExtensionModule";

    using EditorSubsystemAutoRegister = EditorExtensionAutoRegister<EditorSubsystemRegistration>;

    template <typename TSubsystem>
    EditorSubsystemRegistration makeSubsystemRegistration( EditorSubsystemRegistration::Factory pfnFactory )
    {
        return EditorSubsystemRegistration{
            { TSubsystem::kSubsystemName, 0 },
            kRegistrationModuleName,
            pfnFactory,
            &EditorSubsystemRegistration::add<TSubsystem>
        };
    }
} // namespace

/** @brief [EditorSubsystemRegistrationTest] 모듈 이름이 같은 줄만 넣고, 공장이 먼저 받은 것은 다시 만들지 않는다. 매단 범위의 것도 부모에서 찾고 되돌리고, 남은 프레임 일을 셸에 알린다. */
SW_TEST_CASE( EditorSubsystemRegistrationTest, ModuleRowsBuildAMountedScope )
{
    const test::ScopedChainHead<ModuleObjectAutoRegister> guard{ ModuleObjectAutoRegister::getChain() }; // 만들 때 사슬에 달린 지역 등록자를 끝에 뺀다
    SubsystemCollection                                   editorScope;
    EditorSubsystemAutoRegister                           dependentRow{ makeSubsystemRegistration<RegistrationDependentTestSubsystem>( []( SubsystemCollection& scope )
    { (void)scope.emplaceSubsystem<RegistrationDependentTestSubsystem>( EditorSubsystemRegistration::getOrCreate<RegistrationFirstTestSubsystem>( scope ) ); } ) };
    EditorSubsystemAutoRegister                           firstRow{ makeSubsystemRegistration<RegistrationFirstTestSubsystem>( EditorSubsystemRegistration::makeFactory<RegistrationFirstTestSubsystem>() ) };
    dependentRow.attach( editorScope );
    firstRow.attach( editorScope );

    SubsystemCollection& moduleScope = editorScope.mountChildScope( kRegistrationModuleName );
    EditorSubsystemRegistration::addModuleSubsystems( moduleScope, kRegistrationModuleName );
    SW_EXPECT_EQUAL( 2u, moduleScope.getSubsystemCount() ); // 다른 모듈(EditorModule)의 줄은 넣지 않는다
    SW_REQUIRE_TRUE( moduleScope.initializeAll( EngineSubsystemHost::kClient ) );

    RegistrationFirstTestSubsystem* const pFirst = editorScope.find<RegistrationFirstTestSubsystem>();
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_EXPECT_TRUE( &editorScope.get<RegistrationDependentTestSubsystem>()._first == pFirst );

    EditorSubsystem::resetAllToFreshEditor( editorScope );
    SW_EXPECT_EQUAL( 1u, pFirst->_resetCount );

    const test::ScopedAllocationCount allocations;
    const bool                        bPending = EditorSubsystem::isAnyFrameJobPending( editorScope );
    if ( test::ScopedAllocationCount::kCountsAreActive )
        SW_EXPECT_EQUAL( uint64{ 0 }, allocations.getCount() ); // 호스트가 프레임마다 묻는다 — 서브시스템 목록을 만들지 않는다
    SW_EXPECT_FALSE( bPending );                                // 재정의하지 않은 것은 화면을 깨우지 않는다
    pFirst->_bFrameJob = true;
    SW_EXPECT_TRUE( EditorSubsystem::isAnyFrameJobPending( editorScope ) ); // 확장이 매단 범위의 것도 셸의 물음에 답한다

    editorScope.unmountChildScope( kRegistrationModuleName );
    SW_EXPECT_NULL( editorScope.find<RegistrationFirstTestSubsystem>() );
    firstRow.detach( editorScope );
    dependentRow.detach( editorScope );
}

SW_TEST_FILE_END()
