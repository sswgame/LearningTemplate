/**
 * @file ReplayDevCommands.cpp
 * @brief 리플레이 기록 세션(`ReplaySubsystem`)의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details 언리얼 `demorec <name>` · `demostop` 자리다. 파일에는 의도 트랙이 함께 들어 `intent.play` 로도 튼다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"

#include "GameFramework/Runtime/Character/Replay/ReplaySubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ReplayDevCommandsInternalDev
        {
            static void replyError( const utf8* pVerb, const Error& error, string& outReply )
            {
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: could not %#: %# (%#)", pVerb, error.message(), error.detail() );
                outReply = string( replyBuilder.view() );
            }

            static bool runRecord( const vector<string>& listArgument, string& outReply )
            {
                int32 keyIntervalTicks = 0;
                if ( listArgument.size() != 1 || StringUtil::parseInt( string_view( listArgument[0].c_str(), listArgument[0].size() ), keyIntervalTicks ) == false || keyIntervalTicks <= 0 )
                    return false;
                ReplaySubsystem* pReplay = game::findSubsystem<ReplaySubsystem>();
                if ( pReplay == nullptr )
                {
                    outReply = "replay: no game instance";
                    return true;
                }
                const expected<void> started = pReplay->startRecording( static_cast<uint32>( keyIntervalTicks ) );
                if ( started.has_value() == false )
                {
                    replyError( "start recording", started.error(), outReply );
                    return true;
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: recording from tick %# (a key every %# ticks)", pReplay->getRecordingStartTick(), keyIntervalTicks );
                outReply = string( replyBuilder.view() );
                return true;
            }

            static bool runSave( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.size() != 1 )
                    return false;
                ReplaySubsystem* pReplay = game::findSubsystem<ReplaySubsystem>();
                if ( pReplay == nullptr )
                {
                    outReply = "replay: no game instance";
                    return true;
                }
                AbsolutePath path;
                if ( DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[0], path, outReply ) == false )
                    return true;
                const expected<ReplayFile> finished = pReplay->finishRecording();
                if ( finished.has_value() == false )
                {
                    replyError( "save", finished.error(), outReply );
                    return true;
                }
                vector<uint8> bytes;
                finished->write( bytes );
                if ( FileUtil::writeFile( path, bytes.data(), bytes.size() ).has_value() == false )
                {
                    replyError( "save", Error{ ErrorKind::ExternalFailure, "the replay file could not be written", path.c_str() }, outReply );
                    return true;
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "replay: recording stopped, %# chunk(s) written to '%#'", finished->getChunks().size(), path.c_str() );
                outReply = string( replyBuilder.view() );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( ReplayRecord, "replay.record", "replay.record <keyIntervalTicks>", "Start recording a replay of the active scene, with a seek key every N ticks", &ReplayDevCommandsInternalDev::runRecord );
    SW_DEV_COMMAND( ReplaySave, "replay.save", "replay.save <file.swreplay>", "Stop recording and write the replay to a .swreplay file", &ReplayDevCommandsInternalDev::runSave );
} // namespace sw
