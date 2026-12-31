/**
 * @file TestBlackboardHistory.cpp
 * @brief 블랙보드 쓰기가 상태 변경 이력에 남는지를 개발 명령 `state.changes` 의 답으로 봅니다(nogpu).
 */
#include "pch.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBlackboardHistory )

using namespace sw;

namespace
{
    /** @brief 명령 `state.changes` 로 블랙보드 종류를 켜고, 범위 끝에서 끄고 비웁니다. */
    class ScopedBlackboardRecording
    {
    public:
        ScopedBlackboardRecording()
        {
            (void)run( { "clear" } );
            (void)run( { "on", "Blackboard" } ); // 켜졌는지는 케이스가 `isRecordingBlackboard` 로 본다
        }
        ~ScopedBlackboardRecording()
        {
            (void)run( { "off" } );
            (void)run( { "clear" } );
        }
        ScopedBlackboardRecording( const ScopedBlackboardRecording& )            = delete;
        ScopedBlackboardRecording& operator=( const ScopedBlackboardRecording& ) = delete;

        /** @brief 블랙보드 종류만 켜져 있으면 true 입니다. */
        static bool isRecordingBlackboard() { return run( {} ).find( "recording Blackboard," ) != string::npos; }

        /** @brief 지금까지의 기록을 글로 받고 비웁니다. */
        static string takeRecords()
        {
            string text = run( {} );
            (void)run( { "clear" } );
            return text;
        }

        /** @brief 명령을 @p listArgument 로 돌린 답입니다. 명령이 없거나 실패하면 빈 글입니다. */
        static string run( const vector<string>& listArgument )
        {
            const DevCommandRegistration* const pCommand = GameInstanceSubsystem::getSubsystem<DevCommandRegistrySubsystem>().findCommand( "state.changes" );
            if ( pCommand == nullptr )
                return {};
            vector<string> listToken{ "state.changes" };
            for ( const string& argument : listArgument )
            {
                listToken.push_back( argument );
            }
            const DevCommandResult result = DevCommandRegistrySubsystem::runTokens( *pCommand, listToken );
            return result.has_value() ? string( result->toString() ) : string{};
        }
    };
} // namespace

/**
 * @brief [BlackboardHistoryTest] 블랙보드의 쓰기 길(형식 키 · 이름 · 지우기)이 모두 주인 이름 · 키 · 앞 값 · 새 값을 남긴다. 같은 값은 남지 않는다
 * @details 변이: 쓰기 하나가 `Blackboard::assignValue` 를 지나지 않으면 그 단언이 진다.
 */
SW_TEST_CASE( BlackboardHistoryTest, EveryWriteIsRecorded )
{
    static constexpr BlackboardKey<int32> kAlertKey{ "alert" };
    GameObjectManager                     manager;
    Blackboard                            blackboard{ *manager.createGameObject( hashed_string( "TrackedGuard" ) ) };
    blackboard.declare( kAlertKey );

    using Recording = ScopedBlackboardRecording;
    const Recording recording;
    SW_REQUIRE_TRUE( Recording::isRecordingBlackboard() );
    blackboard.set( kAlertKey, 1 );
    SW_EXPECT_TRUE( Recording::takeRecords().find( "Blackboard TrackedGuard alert: '-' -> '1' x1" ) != string::npos ); // `-` 는 두지 않은 값이다
    blackboard.set( kAlertKey, 1 );
    SW_EXPECT_TRUE( Recording::takeRecords().find( "alert" ) == string::npos );
    SW_EXPECT_TRUE( blackboard.setNumberByName( hashed_string( "alert" ), 2.0f ) );
    SW_EXPECT_TRUE( Recording::takeRecords().find( "alert: '1' -> '2' x1" ) != string::npos );
    blackboard.clear();
    SW_EXPECT_TRUE( Recording::takeRecords().find( "alert: '2' -> '-' x1" ) != string::npos );
}

/** @brief [BlackboardHistoryTest] 모르는 종류 이름은 거절하고 켜진 종류를 그대로 둔다 */
SW_TEST_CASE( BlackboardHistoryTest, UnknownTypeIsRefused )
{
    const ScopedBlackboardRecording recording;
    SW_REQUIRE_TRUE( ScopedBlackboardRecording::isRecordingBlackboard() );
    SW_EXPECT_TRUE( ScopedBlackboardRecording::run( { "on", "NoSuchType" } ).empty() );
    SW_EXPECT_TRUE( ScopedBlackboardRecording::isRecordingBlackboard() );
}

SW_TEST_FILE_END()
