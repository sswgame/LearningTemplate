#include "pch.h"

#include "Core/Foundation/expected.h"
#include "Core/Log/DebugReplyLine.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/SceneObjectHash.h"
#include "Engine/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 상태 해시 개발 명령(`state.*`)입니다. */
        struct StateHashCommandsInternal
        {
            /** @brief 기록 중인 이력 서비스입니다. 없거나 꺼져 있으면 그 까닭(명령 답이 문장 그대로다)입니다. */
            [[nodiscard]] static expected<const StateHashHistorySubsystem*> findRecordingHistory()
            {
                const StateHashHistorySubsystem* pHistory = engine::findSubsystem<StateHashHistorySubsystem>();
                if ( pHistory == nullptr )
                    return unexpected( Error{ ErrorKind::NotFound, "state hash history service is not running in this host" } );
                if ( pHistory->isRecording() == false )
                    return unexpected( Error{ ErrorKind::Unsupported, "state hash history is off - start with -gv_stateHashHistory=<ticks>" } );
                return pHistory;
            }

            static DevCommandResult runStateHash( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                string reply;
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                GameObjectManager* pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    return DevCommandFailure::make( "no active scene" );
                }
                vector<StateHashSample> listSample;
                listSample.push_back( StateHashSample{ 0, SceneObjectHash::compute( key, *pManager ) } );
                reply.clear();
                StateHashHistorySubsystem::writeReport( listSample, reply );
                return reply;
            }

            /** @brief `state.objects` — 이름 있는 오브젝트마다 해시(`<16자리 16진 해시> <이름>`)를 답합니다. 어긋난 틱 근처에서 두 프로세스의 답을 견주면 어느 오브젝트가 다른지 나옵니다(`SceneObjectHash::findDifferingObjects`). */
            static DevCommandResult runStateObjects( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                string reply;
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                vector<SceneObjectHash> listObject;
                const expected<uint64>  tick = collectTickedObjects( key, listObject );
                if ( tick.has_value() == false )
                {
                    return DevCommandFailure::make( string( tick.error().message() ) );
                }
                SceneObjectHash::writeTickedObjectReport( *tick, listObject, reply );
                return reply;
            }

            /** @brief `state.objectline` — `state.objects` 와 같은 값(틱 + 오브젝트별 해시)을 한 줄(`SceneObjectHash::writeObjectReportLine`)로 답합니다. 표준 입력으로 묻는 에디터 Sync 탭의 클라이언트 칸이 쓴다. */
            static DevCommandResult runStateObjectLine( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                string replyText;
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                vector<SceneObjectHash> listObject;
                const expected<uint64>  tick = collectTickedObjects( key, listObject );
                if ( tick.has_value() == false )
                {
                    return DevCommandFailure::make( string( tick.error().message() ) );
                }
                if ( SceneObjectHash::writeObjectReportLine( *tick, listObject, replyText ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> reply;
                    reply.appendFormat( "the object report does not fit one line (%# objects, limit %# bytes) - use state.objects", listObject.size(), DebugReplyLine::kMaxBytes );
                    return DevCommandFailure::make( reply.view() );
                }
                return replyText;
            }

            /**
             * @brief 두 `state.objects*` 명령이 같이 쓰는 값입니다. 돌려주는 틱은 이력의 가장 최근 틱이다 — 이력이 없으면 어느 틱의 해시인지 말할 수 없어
             *        답하지 않는다(그 까닭 — 문장이 명령 답이다).
             */
            [[nodiscard]] static expected<uint64> collectTickedObjects( const SceneIterationKey& key, vector<SceneObjectHash>& outListObject )
            {
                const expected<const StateHashHistorySubsystem*> history = findRecordingHistory();
                if ( history.has_value() == false )
                    return unexpected( history.error() );
                StateHashSample latest;
                if ( ( *history )->tryGetLatest( latest ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "state hash history has no tick yet" } );
                GameObjectManager* pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                    return unexpected( Error{ ErrorKind::NotFound, "no active scene" } );
                SceneObjectHash::collectObjects( key, *pManager, outListObject );
                return latest._tick;
            }

            /** @brief 이력의 줄 이름 인자입니다(생략하면 씬 줄). 그 줄이 있는지는 부르는 쪽이 `StateHashHistorySubsystem::hasChannel` 로 본다. */
            [[nodiscard]] static string_view readChannelName( const vector<string>& listArgument, size_t nameIndex )
            {
                return listArgument.size() > nameIndex ? string_view{ listArgument[nameIndex] } : string_view{ StateHashHistorySubsystem::kSceneChannelName };
            }

            /** @brief 그 이름의 줄이 없을 때의 답입니다. */
            [[nodiscard]] static string makeNoChannelReply( string_view channelName )
            {
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "no state hash channel '%#' - state.hashnames lists them", channelName );
                return string( reply.view() );
            }

            static DevCommandResult runStateHashes( const vector<string>& listArgument )
            {
                string     reply;
                uint64     fromTick       = 0;
                uint64     count          = 0;
                const bool bArgumentCount = listArgument.size() == 2 || listArgument.size() == 3;
                const bool bHasFrom       = bArgumentCount && StringUtil::parseUint64( listArgument[0], fromTick );
                const bool bHasCount      = bHasFrom && StringUtil::parseUint64( listArgument[1], count );
                if ( bHasCount == false )
                    return DevCommandFailure::invalidArguments();
                const expected<const StateHashHistorySubsystem*> history = findRecordingHistory();
                if ( history.has_value() == false )
                {
                    return DevCommandFailure::make( string( history.error().message() ) );
                }
                const StateHashHistorySubsystem* pHistory    = *history;
                const string_view                channelName = readChannelName( listArgument, 2 );
                if ( pHistory->hasChannel( channelName ) == false )
                {
                    return DevCommandFailure::make( makeNoChannelReply( channelName ) );
                }
                vector<StateHashSample> listSample;
                pHistory->collectChannel( channelName, fromTick, static_cast<uint32>( count ), listSample );
                reply.clear();
                StateHashHistorySubsystem::writeReport( listSample, reply );
                return reply;
            }

            /** @brief `state.hashnames` — 해시 이력의 줄 이름(씬 줄 `scene` 과 키트가 더한 줄)을 한 줄에 하나씩 답합니다. */
            static DevCommandResult runStateHashNames( const vector<string>& listArgument )
            {
                string reply;
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                const expected<const StateHashHistorySubsystem*> history = findRecordingHistory();
                if ( history.has_value() == false )
                {
                    return DevCommandFailure::make( string( history.error().message() ) );
                }
                const StateHashHistorySubsystem* pHistory = *history;
                vector<string>                   listName;
                pHistory->collectChannelNames( listName );
                reply = StateHashHistorySubsystem::kSceneChannelName;
                reply += '\n';
                for ( const string& name : listName )
                {
                    reply += name;
                    reply += '\n';
                }
                return reply;
            }

            /** @brief `state.hashline <count> [name]` — 가장 최근 @p count 틱의 이력(@p name 은 키트의 줄, 생략하면 씬 줄)을 한 줄(`StateHashHistorySubsystem::writeReportLine`)로 답합니다. 표준 입력으로 묻는 에디터 Sync 탭이 쓴다. */
            static DevCommandResult runStateHashLine( const vector<string>& listArgument )
            {
                string     reply;
                uint64     count     = 0;
                const bool bHasCount = ( listArgument.size() == 1 || listArgument.size() == 2 ) && StringUtil::parseUint64( listArgument[0], count );
                if ( bHasCount == false || count == 0 )
                    return DevCommandFailure::invalidArguments();
                if ( count > StateHashHistorySubsystem::kMaxReportLineSamples )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "count %# does not fit one line (at most %#) - use state.hashes", count, StateHashHistorySubsystem::kMaxReportLineSamples );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                const expected<const StateHashHistorySubsystem*> history = findRecordingHistory();
                if ( history.has_value() == false )
                {
                    return DevCommandFailure::make( string( history.error().message() ) );
                }
                const StateHashHistorySubsystem* pHistory    = *history;
                const string_view                channelName = readChannelName( listArgument, 1 );
                if ( pHistory->hasChannel( channelName ) == false )
                {
                    return DevCommandFailure::make( makeNoChannelReply( channelName ) );
                }
                vector<StateHashSample> listSample;
                StateHashSample         latest;
                if ( pHistory->tryGetLatestChannel( channelName, latest ) )
                {
                    const uint64 fromTick = latest._tick + 1 > count ? latest._tick + 1 - count : 0;
                    pHistory->collectChannel( channelName, fromTick, static_cast<uint32>( count ), listSample );
                }
                if ( StateHashHistorySubsystem::writeReportLine( listSample, reply ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "the hash history does not fit one line (limit %# bytes) - use state.hashes", DebugReplyLine::kMaxBytes );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                return reply;
            }
        };
    } // namespace

    SW_DEV_SCENE_COMMAND( StateHash, "state.hash", "state.hash", "Print the state hash of the active scene right now", &StateHashCommandsInternal::runStateHash );
    SW_DEV_SCENE_COMMAND( StateObjects, "state.objects", "state.objects", "Print one hash per named object of the active scene (compare two processes to find which object differs)",
                          &StateHashCommandsInternal::runStateObjects );
    SW_DEV_COMMAND( StateHashes, "state.hashes", "state.hashes <fromTick> <count> [channel]",
                    "Print the recorded per-tick state hashes (needs -gv_stateHashHistory); channel is a kit's hash line from state.hashnames, default the scene",
                    &StateHashCommandsInternal::runStateHashes );
    SW_DEV_COMMAND( StateHashNames, "state.hashnames", "state.hashnames", "List the state hash history's channels (the scene and the lines kits registered, e.g. destruction, rollback)",
                    &StateHashCommandsInternal::runStateHashNames );
    SW_DEV_COMMAND( StateHashLine, "state.hashline", "state.hashline <count> [channel]",
                    "Print the latest <count> recorded state hashes (of a kit's hash line, default the scene) on one line (the editor Sync tab reads client histories this way)",
                    &StateHashCommandsInternal::runStateHashLine );
    SW_DEV_SCENE_COMMAND( StateObjectLine, "state.objectline", "state.objectline", "Print the state.objects hashes with their tick on one line (the editor Sync tab reads client object hashes this way)",
                          &StateHashCommandsInternal::runStateObjectLine );
} // namespace sw
