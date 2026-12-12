/**
 * @file ReplayDevCommands.cpp
 * @brief 리플레이 세션(`ReplaySubsystem`)의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 트는 재생을 다루는 명령(`replay.seek` · `replay.speed` · `replay.freecam`)은 언리얼 `demoscrub` · `demospeed` 자리다. 기록 · 저장 · 틀기는 시나리오 단계
 *          (`<ReplayStartRecording>` · `<ReplayStopRecording>` · `<ReplayStartPlayback>`), 명령줄(`-replayRecord` · `-replay`), 재생 막대의 불러오기가 한다.
 *          `replay.diff` 는 두 기록의 틱 상태 해시를 견주어 처음 갈라진 틱을 찾고, 두 기록을 차례로 그 틱까지 틀어 오브젝트 해시가 다른 오브젝트를 짚는다.
 */
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneObjectHash.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayPlayer.h"
#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"

namespace sw
{
    namespace
    {
        struct ReplayDevCommandsInternalDev
        {
            /** @brief 리플레이 세션의 오류를 명령 실패로 옮깁니다. @p pVerb 는 못 한 일이다. */
            static unexpected<DevCommandFailure> fail( const utf8* pVerb, const Error& error )
            {
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: could not %#: %# (%#)", pVerb, error.message(), error.detail() );
                return DevCommandFailure::make( replyBuilder.view() );
            }

            static expected<ReplaySubsystem*, DevCommandFailure> findReplay()
            {
                ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
                if ( pReplay == nullptr )
                    return DevCommandFailure::make( "replay: no game instance" );
                return pReplay;
            }

            /** @brief 디스크 경로 인자 하나를 이 빌드의 리플레이로 읽습니다(`ReplaySubsystem::readFile`). 못 읽으면 까닭을 담은 실패입니다. */
            static expected<ReplayFile, DevCommandFailure> readReplay( const string& argument )
            {
                const expected<AbsolutePath, DevCommandFailure> path = DevCommandRegistrySubsystem::readDiskPathArgument( argument );
                if ( path.has_value() == false )
                    return unexpected<DevCommandFailure>( path.error() );
                expected<ReplayFile> read = ReplaySubsystem::readFile( *path );
                if ( read.has_value() == false )
                    return fail( "read", read.error() );
                return std::move( *read );
            }

            /**
             * @brief 탐색 인자를 틱으로 바꿉니다. 정수는 틱, `s` 로 끝나는 수는 기록을 시작한 뒤의 초(`ReplayPlayer::findTickAtTime`)다.
             * @return 형식이 다르거나 음수면 false 입니다.
             */
            static bool parseSeekTarget( const string& argument, const ReplayPlayer& player, uint32& outTick )
            {
                const string_view text( argument.c_str(), argument.size() );
                if ( text.empty() == false && text.back() == 's' )
                {
                    float32  seconds = 0.0f;
                    Duration elapsed;
                    if ( DevCommandRegistrySubsystem::readFloatArgument( text.substr( 0, text.size() - 1 ), 0.0f, MathUtil::kMaxFloat, seconds ) == false ||
                         Duration::fromKeyUnit( seconds, constant::time::kNanosecondsPerSecond, elapsed ) == false )
                        return false;
                    outTick = player.findTickAtTime( elapsed );
                    return true;
                }
                int32 tick = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( text, 0, MathUtil::kMaxInt32, tick ) == false )
                    return false;
                outTick = static_cast<uint32>( tick );
                return true;
            }

            /**
             * @brief @p file 을 틀어 틱 @p tick 까지 그 자리에서 돌고(프레임을 기다리지 않는다) 활성 장면의 오브젝트 해시를 모읍니다. 끝나면 재생을 멈춥니다.
             * @return 모은 해시. 열거나 탐색하지 못했거나 가는 길에 기록과 갈라졌으면 까닭을 담은 실패입니다.
             */
            static expected<vector<SceneObjectHash>, DevCommandFailure> collectObjectsAt( ReplaySubsystem& replay, ReplayFile file, uint32 tick, const utf8* pLabel )
            {
                expected<void> played = replay.startPlayback( std::move( file ) );
                if ( played.has_value() )
                    played = replay.seekPlayback( tick );
                if ( played.has_value() == false )
                {
                    replay.stopPlayback();
                    return fail( pLabel, played.error() );
                }
                // 탐색은 한 번에 상한만큼 나눠 돈다. 갈라지면 세션이 재생을 멈춰 고리가 끝난다.
                while ( replay.isPlaying() && replay.findPlayer()->isSeeking() )
                {
                    replay.update( GameSeconds{} );
                }
                SceneSubsystem* const          pSceneManager = game::findSubsystem<SceneSubsystem>();
                Scene* const                   pScene        = pSceneManager != nullptr ? pSceneManager->getActiveScene() : nullptr;
                const GameObjectManager* const pManager      = pScene != nullptr ? pScene->getObjectManager() : nullptr;
                if ( replay.isPlaying() == false || pManager == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "replay: %# did not reach tick %# (it diverged from its own record or the scene went away - see the log)", pLabel, tick );
                    replay.stopPlayback();
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                vector<SceneObjectHash> listObject;
                ControlSystem::collectStateObjects( *pManager, listObject );
                replay.stopPlayback();
                return listObject;
            }

            static DevCommandResult runSeek( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const expected<ReplaySubsystem*, DevCommandFailure> replay = findReplay();
                if ( replay.has_value() == false )
                    return unexpected<DevCommandFailure>( replay.error() );
                ReplaySubsystem* const    pReplay = *replay;
                const ReplayPlayer* const pPlayer = pReplay->findPlayer();
                if ( pPlayer == nullptr )
                    return DevCommandFailure::make( "replay: nothing is playing (open one from the replay bar or launch with -replay)" );
                uint32 tick = 0;
                if ( parseSeekTarget( listArgument[0], *pPlayer, tick ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<void> sought = pReplay->seekPlayback( tick );
                if ( sought.has_value() == false )
                    return fail( "seek", sought.error() );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: seeking to tick %#", tick );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static DevCommandResult runSpeed( const vector<string>& listArgument )
            {
                uint32 ticksPerFrame = 0;
                if ( listArgument.size() != 1 || DevCommandRegistrySubsystem::readCountArgument( listArgument[0], ticksPerFrame ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<ReplaySubsystem*, DevCommandFailure> replay = findReplay();
                if ( replay.has_value() == false )
                    return unexpected<DevCommandFailure>( replay.error() );
                const expected<void> set = ( *replay )->setPlaybackTicksPerFrame( ticksPerFrame );
                if ( set.has_value() == false )
                    return fail( "set the speed", set.error() );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: %# recorded tick(s) per frame", ticksPerFrame );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static DevCommandResult runFreeCamera( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const string_view argument( listArgument[0].c_str(), listArgument[0].size() );
                const bool        bOn = argument == string_view( "on" );
                if ( bOn == false && argument != string_view( "off" ) )
                    return DevCommandFailure::invalidArguments();
                const expected<ReplaySubsystem*, DevCommandFailure> replay = findReplay();
                if ( replay.has_value() == false )
                    return unexpected<DevCommandFailure>( replay.error() );
                const expected<void> set = ( *replay )->setFreeCamera( bOn );
                if ( set.has_value() == false )
                    return fail( "switch the free camera", set.error() );
                return DevCommandReply::ok( bOn ? "replay: free camera on" : "replay: free camera off" );
            }

            static DevCommandResult runKillcam( const vector<string>& listArgument )
            {
                float32    seconds = 0.0f;
                Duration   length;
                const bool bLengthRead = listArgument.size() == 1 && DevCommandRegistrySubsystem::readPositiveFloatArgument( listArgument[0], seconds ) &&
                                         Duration::fromKeyUnit( seconds, constant::time::kNanosecondsPerSecond, length );
                if ( bLengthRead == false )
                    return DevCommandFailure::invalidArguments();
                const expected<ReplaySubsystem*, DevCommandFailure> replay = findReplay();
                if ( replay.has_value() == false )
                    return unexpected<DevCommandFailure>( replay.error() );
                ReplaySubsystem* const pReplay = *replay;
                const expected<void>   started = pReplay->startKillcam( length );
                if ( started.has_value() == false )
                    return fail( "start the killcam", started.error() );
                // 탐색은 다음 프레임부터 나눠 돌아 재생기가 아직 목표에 서지 않았다. 목표 틱을 답하고, 기록의 끝 틱이 죽은 틱이다.
                const ReplayPlayer&                      player = *pReplay->findPlayer();
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: killcam from tick %# back to death tick %#", player.findTickBeforeEnd( length ), player.getEndTick() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static DevCommandResult runDiff( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 2 )
                    return DevCommandFailure::invalidArguments();
                const expected<ReplaySubsystem*, DevCommandFailure> replay = findReplay();
                if ( replay.has_value() == false )
                    return unexpected<DevCommandFailure>( replay.error() );
                expected<ReplayFile, DevCommandFailure> left = readReplay( listArgument[0] );
                if ( left.has_value() == false )
                    return unexpected<DevCommandFailure>( left.error() );
                expected<ReplayFile, DevCommandFailure> right = readReplay( listArgument[1] );
                if ( right.has_value() == false )
                    return unexpected<DevCommandFailure>( right.error() );
                const expected<optional<uint32>> mismatch = ReplayPlayer::findFirstHashMismatch( *left, *right );
                if ( mismatch.has_value() == false )
                    return fail( "compare", mismatch.error() );
                if ( mismatch->has_value() == false )
                    return DevCommandReply::ok( "replay: no tick differs where both records have a state hash" );
                const uint32                                               tick     = **mismatch;
                const expected<vector<SceneObjectHash>, DevCommandFailure> listLeft = collectObjectsAt( **replay, std::move( *left ), tick, "play the first record" );
                if ( listLeft.has_value() == false )
                    return unexpected<DevCommandFailure>( listLeft.error() );
                const expected<vector<SceneObjectHash>, DevCommandFailure> listRight = collectObjectsAt( **replay, std::move( *right ), tick, "play the second record" );
                if ( listRight.has_value() == false )
                    return unexpected<DevCommandFailure>( listRight.error() );
                vector<string> listName;
                (void)SceneObjectHash::findDifferingObjects( *listLeft, *listRight, listName );
                StringBuilder<constant::buffer::kMax1024> replyBuilder;
                replyBuilder.appendFormat( "replay: the records first differ at tick %#; ", tick );
                if ( listName.empty() )
                {
                    replyBuilder.append( "no object differs at the start of that tick (the difference arose inside the tick before the control step)" );
                }
                else
                {
                    replyBuilder.appendFormat( "%# object(s) differ:", listName.size() );
                    for ( const string& name : listName )
                    {
                        replyBuilder.appendFormat( " %#", name.c_str() );
                    }
                }
                replyBuilder.append( ". The scene now stands at that tick of the second record" );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( ReplaySeek, "replay.seek", "replay.seek <tick | seconds>s", "Seek the playing replay to a tick, or to a time such as 2.5s after the recording started", &ReplayDevCommandsInternalDev::runSeek );
    SW_DEV_COMMAND( ReplaySpeed, "replay.speed", "replay.speed <ticksPerFrame>", "Set how many recorded ticks the playing replay runs per rendered frame (0 pauses)", &ReplayDevCommandsInternalDev::runSpeed );
    SW_DEV_COMMAND( ReplayFreeCamera, "replay.freecam", "replay.freecam <on|off>", "Detach a replay camera from the current view; it is left out of the state hash", &ReplayDevCommandsInternalDev::runFreeCamera );
    SW_DEV_COMMAND( ReplayKillcam, "replay.killcam", "replay.killcam <seconds>", "Replay the last seconds of the recording, then return to this tick and keep recording (local killcam)", &ReplayDevCommandsInternalDev::runKillcam );
    SW_DEV_COMMAND( ReplayDiff, "replay.diff", "replay.diff <a.swreplay> <b.swreplay>", "Find the first tick whose state hash differs between two replays and name the objects that differ there", &ReplayDevCommandsInternalDev::runDiff );
} // namespace sw
