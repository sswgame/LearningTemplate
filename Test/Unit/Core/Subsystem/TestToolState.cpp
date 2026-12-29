// ToolStateTest — 도구 상태 칸이 주인 서브시스템의 되돌리기(`Subsystem::resetToolState`)에 시작 값으로 돌아가는지(nogpu).
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Subsystem/ToolState.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct ToolStateTestAccess @brief `ToolState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ToolStateTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) isOverridden( Object& self, Args&&... args )
        {
            return self.isOverridden( std::forward<Args>( args )... );
        }
    };

    /** @struct ToolStateSlotTestAccess @brief `ToolStateSlot` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ToolStateSlotTestAccess
    {
        static bool isRegistered( const ToolStateSlot& self ) { return self.isRegistered(); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestToolState )

using namespace sw;

namespace
{
    /** @brief 도구 상태 칸 셋을 쥔 서브시스템입니다(원자 값 둘 · 잠금 아래 글 하나). */
    class ToolStateTestSubsystem final : public Subsystem
    {
    public:
        mutex              _mutex;
        ToolState<bool>    _bEnabled{ *this, false };
        ToolState<float32> _volume{ *this, 1.0f };
        ToolState<string>  _stopPass{ *this, string{}, &_mutex };

        SW_SUBSYSTEM_NAME( "ToolStateTest", MemoryTag::EngineMisc );
    };
} // namespace

/** @brief [ToolStateTest] 도구가 바꾼 값은 서브시스템 되돌리기 한 번에 모두 시작 값으로 돌아간다 */
SW_TEST_CASE( ToolStateTest, ResetRestoresEveryStartValue )
{
    ToolStateTestSubsystem subsystem;
    subsystem._bEnabled.set( true );
    subsystem._volume.set( 0.25f );
    {
        ScopedLock<mutex> lock{ subsystem._mutex };
        subsystem._stopPass.set( string{ "GBuffer" } );
    }
    SW_EXPECT_TRUE( subsystem._bEnabled.get() );
    SW_EXPECT_TRUE( ToolStateTestAccess::isOverridden( subsystem._stopPass ) );

    subsystem.resetToolState();
    SW_EXPECT_FALSE( subsystem._bEnabled.get() );
    SW_EXPECT_NEAR( 1.0f, subsystem._volume.get(), 1.0e-6f );
    ScopedLock<mutex> lock{ subsystem._mutex };
    SW_EXPECT_TRUE( subsystem._stopPass.get().empty() );
    SW_EXPECT_FALSE( ToolStateTestAccess::isOverridden( subsystem._stopPass ) );
}

/** @brief [ToolStateTest] 시작 층(사용자 설정 · 기동 인자)은 되돌리기에 남고, 도구 층이 있는 동안은 가려진다 */
SW_TEST_CASE( ToolStateTest, StartLayerSurvivesReset )
{
    ToolStateTestSubsystem subsystem;
    subsystem._volume.setStart( 0.5f );
    SW_EXPECT_NEAR( 0.5f, subsystem._volume.get(), 1.0e-6f );
    subsystem._volume.set( 0.1f );
    subsystem._volume.setStart( 0.75f );
    SW_EXPECT_NEAR( 0.1f, subsystem._volume.get(), 1.0e-6f );

    const uint32 revision = subsystem._volume.getRevision();
    subsystem.resetToolState();
    SW_EXPECT_NEAR( 0.75f, subsystem._volume.get(), 1.0e-6f );
    SW_EXPECT_TRUE( subsystem._volume.getRevision() != revision ); // 값을 다른 스레드로 넘기는 주인은 판이 바뀐 것으로 다시 보낸다
}

/** @brief [ToolStateTest] 주인보다 먼저 만든 칸도 주인에 건 뒤에는 되돌려진다(호스트가 만들어 넘기는 렌더러) */
SW_TEST_CASE( ToolStateTest, LateRegisteredSlotIsReset )
{
    ToolState<int32>       lateSlot{ 3 };
    ToolStateTestSubsystem subsystem;
    SW_EXPECT_FALSE( ToolStateSlotTestAccess::isRegistered( lateSlot ) );
    lateSlot.registerOwner( subsystem );
    lateSlot.set( 7 );
    subsystem.resetToolState();
    SW_EXPECT_EQUAL( 3, lateSlot.get() );
}

SW_TEST_FILE_END()
