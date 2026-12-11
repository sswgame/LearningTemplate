#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"
#include "Dev/Tools/DebugDraw/VisualLoggerSubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 디버그 드로우 · 비주얼 로그의 개발 명령(`debugdraw.*` · `visuallog.*`)입니다. */
        struct DebugDrawCommandsInternal
        {
            static DevCommandResult runDebugDrawCategory( const vector<string>& listArgument )
            {
                if ( engine::isEveryEngineSubsystemBound() == false )
                    return DevCommandFailure::invalidArguments();
                DebugDrawQueueSubsystem& queue = engine::getSubsystem<DebugDrawQueueSubsystem>();
                if ( listArgument.empty() )
                {
                    vector<hashed_string> listCategory;
                    queue.collectCategories( listCategory );
                    string reply = "categories:";
                    for ( const hashed_string& category : listCategory )
                    {
                        reply += ' ';
                        reply += category.c_str();
                        reply += queue.isCategoryEnabled( category ) ? "(on)" : "(off)";
                    }
                    return DevCommandReply::ok( reply );
                }
                bool bOn{ false };
                if ( listArgument.size() != 2 || StringUtil::tryParseBool( listArgument[1], bOn ) == false )
                    return DevCommandFailure::invalidArguments();
                queue.setCategoryEnabled( hashed_string( listArgument[0] ), bOn );
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( "%# %#", listArgument[0], bOn ? "on" : "off" );
                return DevCommandReply::ok( string( builder.view() ) );
            }

            /** @brief 로거가 없을 때(엔진 서비스가 묶이지 않음)의 까닭입니다. */
            static constexpr const utf8* kNoLoggerReason = "vlog: the visual logger is not available";

            /** @brief 개발 명령 `visuallog.*` 가 쓰는 로거입니다. 엔진 서비스가 묶이지 않았으면 nullptr 이고 부르는 쪽이 `kNoLoggerReason` 으로 실패한다. */
            static VisualLoggerSubsystem* findLogger() { return engine::isEveryEngineSubsystemBound() ? engine::findSubsystem<VisualLoggerSubsystem>() : nullptr; }

            static DevCommandResult runOn( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                VisualLoggerSubsystem* pLogger = findLogger();
                if ( pLogger == nullptr )
                    return DevCommandFailure::make( kNoLoggerReason );
                pLogger->setEnabled( true );
                return DevCommandReply::ok( "vlog: recording" );
            }

            static DevCommandResult runOff( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                VisualLoggerSubsystem* pLogger = findLogger();
                if ( pLogger == nullptr )
                    return DevCommandFailure::make( kNoLoggerReason );
                pLogger->setEnabled( false );
                return DevCommandReply::ok( "vlog: stopped (the recorded entries are kept)" );
            }

            static DevCommandResult runClear( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                VisualLoggerSubsystem* pLogger = findLogger();
                if ( pLogger == nullptr )
                    return DevCommandFailure::make( kNoLoggerReason );
                pLogger->clear();
                return DevCommandReply::ok( "vlog: cleared" );
            }

            static DevCommandResult runStatus( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                VisualLoggerSubsystem* pLogger = findLogger();
                if ( pLogger == nullptr )
                    return DevCommandFailure::make( kNoLoggerReason );
                uint64                                   firstFrame = 0;
                uint64                                   lastFrame  = 0;
                const bool                               bHasRange  = pLogger->findFrameRange( firstFrame, lastFrame );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "vlog: %#, %# entries, frames %#..%#, now frame %#", pLogger->isEnabled() ? "recording" : "stopped",
                                           static_cast<uint64>( pLogger->getEntryCount() ), bHasRange ? firstFrame : uint64{ 0 }, bHasRange ? lastFrame : uint64{ 0 }, pLogger->getFrame() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static DevCommandResult runSave( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const expected<AbsolutePath, DevCommandFailure> filePath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[0] );
                if ( filePath.has_value() == false )
                    return DevCommandFailure::make( filePath.error()._reason );
                VisualLoggerSubsystem* pLogger = findLogger();
                if ( pLogger == nullptr )
                    return DevCommandFailure::make( kNoLoggerReason );
                if ( pLogger->saveToFile( *filePath ) == false )
                    return DevCommandFailure::make( "vlog: could not write the file" );
                return DevCommandReply::ok( "vlog: saved" );
            }

            static DevCommandResult runReplay( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                int32 frame = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 0, MathUtil::kMaxInt32, frame ) == false )
                    return DevCommandFailure::invalidArguments();
                VisualLoggerSubsystem*   pLogger = findLogger();
                DebugDrawQueueSubsystem* pQueue  = engine::isEveryEngineSubsystemBound() ? engine::findSubsystem<DebugDrawQueueSubsystem>() : nullptr;
                if ( pLogger == nullptr )
                    return DevCommandFailure::make( kNoLoggerReason );
                if ( pQueue == nullptr )
                    return DevCommandFailure::make( "vlog: no debug draw queue" );
                const GameObjectManager* const pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::make( "vlog: no active scene" );
                const uint32                             count = pLogger->replayFrame( *pQueue, pManager->getWorldOrigin(), static_cast<uint64>( frame ), 0, hashed_string{} );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "vlog: replayed %# entries of frame %#", count, static_cast<uint64>( frame ) );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 감시 값 `VisualLog.Recording` — 시각 로그가 기록 중이면 1 입니다. 로거가 없으면 읽지 못한다. */
            [[nodiscard]] static bool readRecording( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const VisualLoggerSubsystem* const pLogger = findLogger();
                if ( pLogger == nullptr )
                    return false;
                outValue = pLogger->isEnabled() ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( DebugDrawCategory, "debugdraw.category", "debugdraw.category [<name> <on|off>]", "List or toggle DebugDrawQueueSubsystem categories",
                    &DebugDrawCommandsInternal::runDebugDrawCategory );
    SW_DEV_COMMAND( VisualLogOn, "visuallog.on", "visuallog.on", "Start recording visual log entries", &DebugDrawCommandsInternal::runOn );
    SW_DEV_COMMAND( VisualLogOff, "visuallog.off", "visuallog.off", "Stop recording visual log entries (kept)", &DebugDrawCommandsInternal::runOff );
    SW_DEV_COMMAND( VisualLogClear, "visuallog.clear", "visuallog.clear", "Drop every recorded visual log entry", &DebugDrawCommandsInternal::runClear );
    SW_DEV_COMMAND( VisualLogStatus, "visuallog.status", "visuallog.status", "Show whether the visual log records and how many entries it holds", &DebugDrawCommandsInternal::runStatus );
    SW_DEV_COMMAND( VisualLogSave, "visuallog.save", "visuallog.save <file.vlog.json>", "Write the recorded visual log to a file", &DebugDrawCommandsInternal::runSave );
    SW_DEV_COMMAND( VisualLogReplay, "visuallog.replay", "visuallog.replay <frame>", "Draw the shapes of a recorded frame through the debug draw queue for one frame", &DebugDrawCommandsInternal::runReplay );
    SW_AUTOMATION_WATCH( visualLogRecording, "VisualLog.Recording", "1 while the visual logger records entries (visuallog.on)", &DebugDrawCommandsInternal::readRecording, Simulation );
} // namespace sw
