#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"
#include "Dev/Tools/DebugDraw/VisualLoggerSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 디버그 드로우 · 비주얼 로그의 개발 명령(`debugdraw.*` · `screen.message` · `visuallog.*`)입니다. */
        struct DebugDrawDevCommandsInternal
        {
            /** @brief `screen.message` 가 시간을 받지 않았을 때 글을 두는 시간입니다. */
            static constexpr Duration kDefaultScreenMessageDuration = Duration::fromSeconds( 5 );
            /** @brief `screen.message` 의 글 색(노랑)입니다. */
            static constexpr float4 kScreenMessageColor{ 1.0f, 0.9f, 0.2f, 1.0f };

            /** @brief `screen.message <text> [seconds]` — 게임 화면에 글 한 줄을 띄웁니다. 빈칸이 든 글은 따옴표로 묶는다. 원격 조종이 화면을 보는 사람에게 알린다. */
            static DevCommandResult runScreenMessage( const vector<string>& listArgument )
            {
                float32 seconds = kDefaultScreenMessageDuration.toSecondsFloat32();
                if ( listArgument.size() == 2 && DevCommandRegistrySubsystem::readPositiveFloatArgument( listArgument[1], seconds ) == false )
                    return DevCommandFailure::invalidArguments();
                engine::EngineScopeUtil::getSubsystem<DebugDrawQueueSubsystem>().showScreenMessage( {}, listArgument[0], kScreenMessageColor, Duration::fromSeconds( seconds ) );
                return DevCommandReply::okFormat( "showing for %# s", seconds );
            }

            static DevCommandResult runDebugDrawCategory( const vector<string>& listArgument )
            {
                DebugDrawQueueSubsystem* const pQueue = engine::EngineScopeUtil::findSubsystem<DebugDrawQueueSubsystem>();
                if ( pQueue == nullptr )
                    return DevCommandFailure::make( "debugdraw.category: no debug draw queue" );
                DebugDrawQueueSubsystem& queue = *pQueue;
                if ( listArgument.empty() )
                {
                    vector<hashed_string> listCategory;
                    queue.collectCategories( listCategory );
                    DevCommandReply reply = DevCommandReply::ok();
                    reply.append( "categories:" );
                    for ( const hashed_string& category : listCategory )
                    {
                        reply.appendFormat( " %#%#", category.c_str(), queue.isCategoryEnabled( category ) ? "(on)" : "(off)" );
                    }
                    return reply;
                }
                bool bOn{ false };
                if ( StringUtil::tryParseBool( listArgument[1], bOn ) == false )
                    return DevCommandFailure::invalidArguments();
                queue.setCategoryEnabled( hashed_string( listArgument[0] ), bOn );
                return DevCommandReply::okFormat( "%# %#", listArgument[0], bOn ? "on" : "off" );
            }

            static DevCommandResult runDebugDrawOcclusion( const vector<string>& listArgument )
            {
                DebugDrawQueueSubsystem* const pQueue = engine::EngineScopeUtil::findSubsystem<DebugDrawQueueSubsystem>();
                if ( pQueue == nullptr )
                    return DevCommandFailure::make( "debugdraw.occlusion: no debug draw queue" );
                bool bOn{ false };
                if ( StringUtil::tryParseBool( listArgument[1], bOn ) == false )
                    return DevCommandFailure::invalidArguments();
                pQueue->setCategoryOccluded( hashed_string( listArgument[0] ), bOn );
                return DevCommandReply::okFormat( "%# %#", listArgument[0], bOn ? "occluded" : "always visible" );
            }

            /** @brief 개발 명령 `visuallog.*` 가 쓰는 로거입니다. 엔진 서비스가 묶이지 않았으면 nullptr 입니다(감시 값은 읽지 못함으로, 명령은 `findLoggerOrFailure` 로 실패). */
            static VisualLoggerSubsystem* findLogger() { return engine::EngineScopeUtil::findSubsystem<VisualLoggerSubsystem>(); }

            /** @brief `findLogger` 이되 없으면 명령이 돌려줄 실패(엔진 서비스가 묶이지 않음)를 담습니다. */
            static expected<VisualLoggerSubsystem*, DevCommandFailure> findLoggerOrFailure()
            {
                VisualLoggerSubsystem* const pLogger = findLogger();
                if ( pLogger == nullptr )
                    return DevCommandFailure::make( "vlog: the visual logger is not available" );
                return pLogger;
            }

            static DevCommandResult runOn( const vector<string>& /*listArgument*/ )
            {
                const expected<VisualLoggerSubsystem*, DevCommandFailure> logger = findLoggerOrFailure();
                if ( logger.has_value() == false )
                    return DevCommandFailure::make( logger.error() );
                VisualLoggerSubsystem* const pLogger = *logger;
                pLogger->setEnabled( true );
                return DevCommandReply::ok( "vlog: recording" );
            }

            static DevCommandResult runOff( const vector<string>& /*listArgument*/ )
            {
                const expected<VisualLoggerSubsystem*, DevCommandFailure> logger = findLoggerOrFailure();
                if ( logger.has_value() == false )
                    return DevCommandFailure::make( logger.error() );
                VisualLoggerSubsystem* const pLogger = *logger;
                pLogger->setEnabled( false );
                return DevCommandReply::ok( "vlog: stopped (the recorded entries are kept)" );
            }

            static DevCommandResult runClear( const vector<string>& /*listArgument*/ )
            {
                const expected<VisualLoggerSubsystem*, DevCommandFailure> logger = findLoggerOrFailure();
                if ( logger.has_value() == false )
                    return DevCommandFailure::make( logger.error() );
                VisualLoggerSubsystem* const pLogger = *logger;
                pLogger->clear();
                return DevCommandReply::ok( "vlog: cleared" );
            }

            static DevCommandResult runStatus( const vector<string>& /*listArgument*/ )
            {
                const expected<VisualLoggerSubsystem*, DevCommandFailure> logger = findLoggerOrFailure();
                if ( logger.has_value() == false )
                    return DevCommandFailure::make( logger.error() );
                VisualLoggerSubsystem* const pLogger    = *logger;
                uint64                       firstFrame = 0;
                uint64                       lastFrame  = 0;
                const bool                   bHasRange  = pLogger->tryGetFrameRange( firstFrame, lastFrame );
                return DevCommandReply::okFormat( "vlog: %#, %# entries, frames %#..%#, now frame %#", pLogger->isEnabled() ? "recording" : "stopped",
                                                  static_cast<uint64>( pLogger->getEntryCount() ), bHasRange ? firstFrame : uint64{ 0 }, bHasRange ? lastFrame : uint64{ 0 }, pLogger->getFrame() );
            }

            static DevCommandResult runSave( const vector<string>& listArgument )
            {
                const expected<AbsolutePath, DevCommandFailure> filePath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[0] );
                if ( filePath.has_value() == false )
                    return DevCommandFailure::make( filePath.error() );
                const expected<VisualLoggerSubsystem*, DevCommandFailure> logger = findLoggerOrFailure();
                if ( logger.has_value() == false )
                    return DevCommandFailure::make( logger.error() );
                VisualLoggerSubsystem* const pLogger = *logger;
                if ( pLogger->saveToFile( *filePath ) == false )
                    return DevCommandFailure::make( "vlog: could not write the file" );
                return DevCommandReply::ok( "vlog: saved" );
            }

            static DevCommandResult runReplay( const vector<string>& listArgument )
            {
                int32 frame = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 0, MathUtil::kMaxInt32, frame ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<VisualLoggerSubsystem*, DevCommandFailure> logger = findLoggerOrFailure();
                if ( logger.has_value() == false )
                    return DevCommandFailure::make( logger.error() );
                VisualLoggerSubsystem* const   pLogger = *logger;
                DebugDrawQueueSubsystem* const pQueue  = engine::EngineScopeUtil::findSubsystem<DebugDrawQueueSubsystem>();
                if ( pQueue == nullptr )
                    return DevCommandFailure::make( "vlog: no debug draw queue" );
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                const uint32 count = pLogger->replayFrame( *pQueue, pManager->getWorldOrigin(), static_cast<uint64>( frame ), 0, hashed_string{} );
                return DevCommandReply::okFormat( "vlog: replayed %# entries of frame %#", count, static_cast<uint64>( frame ) );
            }

            /** @brief 감시 값 `VisualLog.Recording` — 시각 로그가 기록 중이면 1 입니다. 로거가 없으면 읽지 못한다. */
            [[nodiscard]] static bool tryGetRecording( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const VisualLoggerSubsystem* const pLogger = findLogger();
                if ( pLogger == nullptr )
                    return false;
                outValue = pLogger->isEnabled() ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( DebugDrawCategory, "debugdraw.category", "debugdraw.category [<name> <on|off>]", "List or toggle DebugDrawQueueSubsystem categories",
                    &DebugDrawDevCommandsInternal::runDebugDrawCategory );
    SW_DEV_COMMAND( ScreenMessage, "screen.message", "screen.message <text> [seconds]", "Show a line of text on the game screen (quote text with spaces)", &DebugDrawDevCommandsInternal::runScreenMessage );
    SW_DEV_COMMAND( DebugDrawOcclusion, "debugdraw.occlusion", "debugdraw.occlusion <name> <on|off>", "Hide the shapes of a DebugDrawQueueSubsystem category behind the scene (main view, needs gv_occlusionCulling)",
                    &DebugDrawDevCommandsInternal::runDebugDrawOcclusion );
    SW_DEV_COMMAND( VisualLogOn, "visuallog.on", "visuallog.on", "Start recording visual log entries", &DebugDrawDevCommandsInternal::runOn );
    SW_DEV_COMMAND( VisualLogOff, "visuallog.off", "visuallog.off", "Stop recording visual log entries (kept)", &DebugDrawDevCommandsInternal::runOff );
    SW_DEV_COMMAND( VisualLogClear, "visuallog.clear", "visuallog.clear", "Drop every recorded visual log entry", &DebugDrawDevCommandsInternal::runClear );
    SW_DEV_COMMAND( VisualLogStatus, "visuallog.status", "visuallog.status", "Show whether the visual log records and how many entries it holds", &DebugDrawDevCommandsInternal::runStatus );
    SW_DEV_COMMAND( VisualLogSave, "visuallog.save", "visuallog.save <file.vlog.json>", "Write the recorded visual log to a file", &DebugDrawDevCommandsInternal::runSave );
    SW_DEV_COMMAND( VisualLogReplay, "visuallog.replay", "visuallog.replay <frame>", "Draw the shapes of a recorded frame through the debug draw queue for one frame", &DebugDrawDevCommandsInternal::runReplay );
    SW_AUTOMATION_WATCH( visualLogRecording, "VisualLog.Recording", "1 while the visual logger records entries (visuallog.on)", &DebugDrawDevCommandsInternal::tryGetRecording, Simulation );
} // namespace sw
