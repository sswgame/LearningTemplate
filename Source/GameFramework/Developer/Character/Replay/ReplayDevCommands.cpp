/**
 * @file ReplayDevCommands.cpp
 * @brief 리플레이 세션(`ReplaySubsystem`)의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 언리얼 `demorec <name>` · `demostop` · `demoplay <name>` · `demoscrub <seconds>` 자리다. 파일에는 의도 트랙이 함께 들어 `intent.play` 로도 튼다.
 *          `replay.diff` 는 두 기록의 틱 상태 해시를 견주어 처음 갈라진 틱을 찾고, 두 기록을 차례로 그 틱까지 틀어 오브젝트 해시가 다른 오브젝트를 짚는다.
 */
#include "pch.h"

#include "Core/Foundation/Duration.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneObjectHash.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Replay/ReplayPlayer.h"
#include "GameFramework/Runtime/Character/Replay/ReplaySubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        // 명령이 일을 못 하면 까닭을 답에 두고 false 다. 시나리오 `<DevCommand>` 가 그 답으로 실패를 적으므로 답 글을 로그에서 찾아 짐작하지 않는다.
        struct ReplayDevCommandsInternalDev
        {
            static void replyError( const utf8* pVerb, const Error& error, string& outReply )
            {
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: could not %#: %# (%#)", pVerb, error.message(), error.detail() );
                outReply = string( replyBuilder.view() );
            }

            static ReplaySubsystem* findReplay( string& outReply )
            {
                ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>();
                if ( pReplay == nullptr )
                    outReply = "replay: no game instance";
                return pReplay;
            }

            /** @brief 디스크 경로 인자 하나를 이 빌드의 리플레이로 읽습니다(`ReplaySubsystem::readFile`). 못 읽으면 까닭을 답에 두고 false 입니다. */
            static bool readReplay( const string& argument, ReplayFile& outFile, string& outReply )
            {
                const expected<AbsolutePath, DevCommandFailure> path = DevCommandRegistrySubsystem::readDiskPathArgument( argument );
                if ( path.has_value() == false )
                {
                    outReply = path.error()._reason;
                    return false;
                }
                expected<ReplayFile> read = ReplaySubsystem::readFile( *path );
                if ( read.has_value() == false )
                {
                    replyError( "read", read.error(), outReply );
                    return false;
                }
                outFile = std::move( *read );
                return true;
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
                    if ( StringUtil::parseFloat( text.substr( 0, text.size() - 1 ), seconds ) == false || seconds < 0.0f ||
                         Duration::fromKeyUnit( seconds, constant::time::kNanosecondsPerSecond, elapsed ) == false )
                        return false;
                    outTick = player.findTickAtTime( elapsed );
                    return true;
                }
                int32 tick = 0;
                if ( StringUtil::parseInt( text, tick ) == false || tick < 0 )
                    return false;
                outTick = static_cast<uint32>( tick );
                return true;
            }

            /**
             * @brief @p file 을 틀어 틱 @p tick 까지 그 자리에서 돌고(프레임을 기다리지 않는다) 활성 장면의 오브젝트 해시를 모읍니다. 끝나면 재생을 멈춥니다.
             * @return 열거나 탐색하지 못했거나 가는 길에 기록과 갈라졌으면 까닭을 답에 두고 false 입니다.
             */
            static bool collectObjectsAt( ReplaySubsystem& replay, ReplayFile file, uint32 tick, const utf8* pLabel, vector<SceneObjectHash>& outListObject, string& outReply )
            {
                expected<void> played = replay.startPlayback( std::move( file ) );
                if ( played.has_value() )
                    played = replay.seekPlayback( tick );
                if ( played.has_value() == false )
                {
                    replyError( pLabel, played.error(), outReply );
                    replay.stopPlayback();
                    return false;
                }
                // 탐색은 한 번에 상한만큼 나눠 돈다. 갈라지면 세션이 재생을 멈춰 고리가 끝난다.
                while ( replay.isPlaying() && replay.findPlayer()->isSeeking() )
                {
                    replay.update( 0.0f );
                }
                SceneSubsystem* const          pSceneManager = game::findSubsystem<SceneSubsystem>();
                Scene* const                   pScene        = pSceneManager != nullptr ? pSceneManager->getActiveScene() : nullptr;
                const GameObjectManager* const pManager      = pScene != nullptr ? pScene->getObjectManager() : nullptr;
                if ( replay.isPlaying() == false || pManager == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "replay: %# did not reach tick %# (it diverged from its own record or the scene went away - see the log)", pLabel, tick );
                    outReply = string( replyBuilder.view() );
                    replay.stopPlayback();
                    return false;
                }
                ControlSystem::collectStateObjects( *pManager, outListObject );
                replay.stopPlayback();
                return true;
            }

            static DevCommandResult runRecord( const vector<string>& listArgument )
            {
                string reply;
                int32  keyIntervalTicks = 0;
                if ( listArgument.size() != 1 || StringUtil::parseInt( string_view( listArgument[0].c_str(), listArgument[0].size() ), keyIntervalTicks ) == false || keyIntervalTicks <= 0 )
                    return DevCommandFailure::invalidArguments();
                ReplaySubsystem* const pReplay = findReplay( reply );
                if ( pReplay == nullptr )
                    return DevCommandFailure::make( reply );
                const expected<void> started = pReplay->startRecording( static_cast<uint32>( keyIntervalTicks ) );
                if ( started.has_value() == false )
                {
                    replyError( "start recording", started.error(), reply );
                    return DevCommandFailure::make( reply );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: recording from tick %# (a key every %# ticks)", pReplay->getRecordingStartTick(), keyIntervalTicks );
                return string( replyBuilder.view() );
            }

            static DevCommandResult runSave( const vector<string>& listArgument )
            {
                string reply;
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                ReplaySubsystem* const pReplay = findReplay( reply );
                if ( pReplay == nullptr )
                    return DevCommandFailure::make( reply );
                const expected<AbsolutePath, DevCommandFailure> readPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[0] );
                if ( readPath.has_value() == false )
                    return DevCommandFailure::make( readPath.error()._reason );
                const AbsolutePath&        path     = *readPath;
                const expected<ReplayFile> finished = pReplay->finishRecording();
                if ( finished.has_value() == false )
                {
                    replyError( "save", finished.error(), reply );
                    return DevCommandFailure::make( reply );
                }
                const expected<void> written = finished->writeFile( path );
                if ( written.has_value() == false )
                {
                    replyError( "save", written.error(), reply );
                    return DevCommandFailure::make( reply );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: recording stopped, %# chunk(s) written to '%#'", finished->getChunks().size(), path.c_str() );
                return string( replyBuilder.view() );
            }

            static DevCommandResult runPlay( const vector<string>& listArgument )
            {
                string reply;
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                ReplaySubsystem* const pReplay = findReplay( reply );
                ReplayFile             file;
                if ( pReplay == nullptr || readReplay( listArgument[0], file, reply ) == false )
                    return DevCommandFailure::make( reply );
                const expected<void> started = pReplay->startPlayback( std::move( file ) );
                if ( started.has_value() == false )
                {
                    replyError( "play", started.error(), reply );
                    return DevCommandFailure::make( reply );
                }
                const ReplayPlayer&                      player = *pReplay->findPlayer();
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: playing '%#' up to tick %#", listArgument[0].c_str(), player.getEndTick() );
                return string( replyBuilder.view() );
            }

            static DevCommandResult runSeek( const vector<string>& listArgument )
            {
                string reply;
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                ReplaySubsystem* const pReplay = findReplay( reply );
                if ( pReplay == nullptr )
                    return DevCommandFailure::make( reply );
                const ReplayPlayer* const pPlayer = pReplay->findPlayer();
                if ( pPlayer == nullptr )
                {
                    return DevCommandFailure::make( "replay: nothing is playing (replay.play <file.swreplay>)" );
                }
                uint32 tick = 0;
                if ( parseSeekTarget( listArgument[0], *pPlayer, tick ) == false )
                    return DevCommandFailure::make( reply );
                const expected<void> sought = pReplay->seekPlayback( tick );
                if ( sought.has_value() == false )
                {
                    replyError( "seek", sought.error(), reply );
                    return DevCommandFailure::make( reply );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: seeking to tick %#", tick );
                return string( replyBuilder.view() );
            }

            static DevCommandResult runSpeed( const vector<string>& listArgument )
            {
                string reply;
                uint32 ticksPerFrame = 0;
                if ( listArgument.size() != 1 || DevCommandRegistrySubsystem::readCountArgument( listArgument[0], ticksPerFrame ) == false )
                    return DevCommandFailure::invalidArguments();
                ReplaySubsystem* const pReplay = findReplay( reply );
                if ( pReplay == nullptr )
                    return DevCommandFailure::make( reply );
                const expected<void> set = pReplay->setPlaybackTicksPerFrame( ticksPerFrame );
                if ( set.has_value() == false )
                {
                    replyError( "set the speed", set.error(), reply );
                    return DevCommandFailure::make( reply );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: %# recorded tick(s) per frame", ticksPerFrame );
                return string( replyBuilder.view() );
            }

            static DevCommandResult runFreeCamera( const vector<string>& listArgument )
            {
                string reply;
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const string_view argument( listArgument[0].c_str(), listArgument[0].size() );
                const bool        bOn = argument == string_view( "on" );
                if ( bOn == false && argument != string_view( "off" ) )
                    return DevCommandFailure::invalidArguments();
                ReplaySubsystem* const pReplay = findReplay( reply );
                if ( pReplay == nullptr )
                    return DevCommandFailure::make( reply );
                const expected<void> set = pReplay->setFreeCamera( bOn );
                if ( set.has_value() == false )
                {
                    replyError( "switch the free camera", set.error(), reply );
                    return DevCommandFailure::make( reply );
                }
                return bOn ? "replay: free camera on" : "replay: free camera off";
            }

            static DevCommandResult runKillcam( const vector<string>& listArgument )
            {
                string   reply;
                float32  seconds = 0.0f;
                Duration length;
                if ( listArgument.size() != 1 || StringUtil::parseFloat( string_view( listArgument[0].c_str(), listArgument[0].size() ), seconds ) == false || ( seconds > 0.0f ) == false ||
                     Duration::fromKeyUnit( seconds, constant::time::kNanosecondsPerSecond, length ) == false )
                    return DevCommandFailure::invalidArguments();
                ReplaySubsystem* const pReplay = findReplay( reply );
                if ( pReplay == nullptr )
                    return DevCommandFailure::make( reply );
                const expected<void> started = pReplay->startKillcam( length );
                if ( started.has_value() == false )
                {
                    replyError( "start the killcam", started.error(), reply );
                    return DevCommandFailure::make( reply );
                }
                // 탐색은 다음 프레임부터 나눠 돌아 재생기가 아직 목표에 서지 않았다. 목표 틱을 답하고, 기록의 끝 틱이 죽은 틱이다.
                const ReplayPlayer&                      player = *pReplay->findPlayer();
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: killcam from tick %# back to death tick %#", player.findTickBeforeEnd( length ), player.getEndTick() );
                return string( replyBuilder.view() );
            }

            static DevCommandResult runDiff( const vector<string>& listArgument )
            {
                string reply;
                if ( listArgument.size() != 2 )
                    return DevCommandFailure::invalidArguments();
                ReplaySubsystem* const pReplay = findReplay( reply );
                ReplayFile             left;
                ReplayFile             right;
                if ( pReplay == nullptr || readReplay( listArgument[0], left, reply ) == false || readReplay( listArgument[1], right, reply ) == false )
                    return DevCommandFailure::make( reply );
                const expected<optional<uint32>> mismatch = ReplayPlayer::findFirstHashMismatch( left, right );
                if ( mismatch.has_value() == false )
                {
                    replyError( "compare", mismatch.error(), reply );
                    return DevCommandFailure::make( reply );
                }
                if ( mismatch->has_value() == false )
                {
                    return "replay: no tick differs where both records have a state hash";
                }
                const uint32            tick = **mismatch;
                vector<SceneObjectHash> listLeft;
                vector<SceneObjectHash> listRight;
                if ( collectObjectsAt( *pReplay, std::move( left ), tick, "play the first record", listLeft, reply ) == false ||
                     collectObjectsAt( *pReplay, std::move( right ), tick, "play the second record", listRight, reply ) == false )
                    return DevCommandFailure::make( reply );
                vector<string> listName;
                (void)SceneObjectHash::findDifferingObjects( listLeft, listRight, listName );
                StringBuilder<constant::buffer::kMax1024> replyBuilder;
                replyBuilder.appendFormat( "replay: the records first differ at tick %#; ", tick );
                if ( listName.empty() )
                    replyBuilder.append( "no object differs at the start of that tick (the difference arose inside the tick before the control step)" );
                else
                {
                    replyBuilder.appendFormat( "%# object(s) differ:", listName.size() );
                    for ( const string& name : listName )
                    {
                        replyBuilder.appendFormat( " %#", name.c_str() );
                    }
                }
                replyBuilder.append( ". The scene now stands at that tick of the second record" );
                return string( replyBuilder.view() );
            }
        };
    } // namespace

    SW_DEV_COMMAND( ReplayRecord, "replay.record", "replay.record <keyIntervalTicks>", "Start recording a replay of the active scene, with a seek key every N ticks", &ReplayDevCommandsInternalDev::runRecord );
    SW_DEV_COMMAND( ReplaySave, "replay.save", "replay.save <file.swreplay>", "Stop recording and write the replay to a .swreplay file", &ReplayDevCommandsInternalDev::runSave );
    SW_DEV_COMMAND( ReplayPlay, "replay.play", "replay.play <file.swreplay>", "Play a replay into the active scene, one recorded tick per frame, stopping at its end or where its state hash diverges", &ReplayDevCommandsInternalDev::runPlay );
    SW_DEV_COMMAND( ReplaySeek, "replay.seek", "replay.seek <tick | seconds>s", "Seek the playing replay to a tick, or to a time such as 2.5s after the recording started", &ReplayDevCommandsInternalDev::runSeek );
    SW_DEV_COMMAND( ReplaySpeed, "replay.speed", "replay.speed <ticksPerFrame>", "Set how many recorded ticks the playing replay runs per rendered frame (0 pauses)", &ReplayDevCommandsInternalDev::runSpeed );
    SW_DEV_COMMAND( ReplayFreeCamera, "replay.freecam", "replay.freecam <on|off>", "Detach a replay camera from the current view; it is left out of the state hash", &ReplayDevCommandsInternalDev::runFreeCamera );
    SW_DEV_COMMAND( ReplayKillcam, "replay.killcam", "replay.killcam <seconds>", "Replay the last seconds of the recording, then return to this tick and keep recording (local killcam)", &ReplayDevCommandsInternalDev::runKillcam );
    SW_DEV_COMMAND( ReplayDiff, "replay.diff", "replay.diff <a.swreplay> <b.swreplay>", "Find the first tick whose state hash differs between two replays and name the objects that differ there", &ReplayDevCommandsInternalDev::runDiff );
} // namespace sw
