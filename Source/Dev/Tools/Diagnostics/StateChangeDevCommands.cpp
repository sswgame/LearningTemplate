/**
 * @file StateChangeDevCommands.cpp
 * @brief 상태 변경 이력의 개발 명령 `state.changes` 와 HUD 섹션 `statechanges` 입니다 — 종류마다 켜고 끄고, 누가 무엇을 무엇으로 바꿨는지 줄로 냅니다.
 */
#include "pch.h"

#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/DebugHUDSectionWriter.inl"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Diagnostics/StateChangeHistorySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct StateChangeDevCommandsInternal
        {
            static constexpr size_t kMaxReplyRecords = 32;  ///< 답에 적는 줄 수(나머지는 수만 적는다)
            static constexpr size_t kMaxHUDRecords   = 8;   ///< HUD 에 적는 항목 수(Debug Stats 창 · `hud.print` 는 전부 적는다)
            static constexpr int32  kSectionOrder    = 260; ///< HUD 섹션 순서(작을수록 위)

            static DevCommandReply describeRecords( const StateChangeHistorySubsystem& history )
            {
                vector<StateChangeHistorySubsystem::Record> listRecord;
                history.copyRecords( listRecord );
                DevCommandReply reply = DevCommandReply::okFormat( "state change recording %#, %# records", history.describeRecording().c_str(), static_cast<uint32>( listRecord.size() ) );
                for ( size_t index = 0; index < listRecord.size() && index < kMaxReplyRecords; ++index )
                {
                    const StateChangeHistorySubsystem::Record& record = listRecord[index];
                    reply.appendFormat( "\n%#: '%#' -> '%#' x%# by %#", StateChangeHistorySubsystem::formatTarget( record ).c_str(), record._previous.c_str(), record._current.c_str(), record._count,
                                        history.findCaller( record._stack ).c_str() );
                }
                return reply;
            }

            static DevCommandResult runStateChanges( const vector<string>& listArgument )
            {
                StateChangeHistorySubsystem* const pHistory = engine::EngineScopeUtil::findSubsystem<StateChangeHistorySubsystem>();
                if ( pHistory == nullptr )
                    return DevCommandFailure::make( "no state change history in this process" );
                if ( listArgument.empty() )
                    return describeRecords( *pHistory );
                if ( listArgument[0] == "clear" )
                {
                    pHistory->clear();
                    return describeRecords( *pHistory );
                }
                bool bRecording = false;
                if ( DevCommandRegistrySubsystem::readOptionalBoolArgument( listArgument, 0, bRecording ) == false )
                    return DevCommandFailure::invalidArguments();
                if ( listArgument.size() == 1 )
                {
                    pHistory->setAllRecording( bRecording );
                    return describeRecords( *pHistory );
                }
                const optional<StateChangeType> type = EnumNameCache::tryParseEnum<StateChangeType>( listArgument[1] );
                if ( type.has_value() == false )
                    return DevCommandFailure::invalidArguments();
                pHistory->setRecording( *type, bRecording );
                return describeRecords( *pHistory );
            }

            /** @brief HUD 섹션 `statechanges` — 켜진 종류와 최근 변경: 무엇을, 앞 값 -> 새 값, 바꾼 코드. */
            static void writeSection( DebugHUDSectionWriter& writer )
            {
                const StateChangeHistorySubsystem* const pHistory = engine::EngineScopeUtil::findSubsystem<StateChangeHistorySubsystem>();
                if ( pHistory == nullptr )
                    return;
                const string recordingText = pHistory->describeRecording();
                writer.addLine( "recording", recordingText == "off" ? string_view{ "off (state.changes on)" } : string_view{ recordingText } );
                vector<StateChangeHistorySubsystem::Record> listRecord;
                pHistory->copyRecords( listRecord );
                for ( size_t index = 0; index < writer.getShownCount( listRecord.size(), kMaxHUDRecords ); ++index )
                {
                    const StateChangeHistorySubsystem::Record& record = listRecord[index];
                    writer.addLineFormat( StateChangeHistorySubsystem::formatTarget( record ), "%# -> %# x%#", record._previous.c_str(), record._current.c_str(), record._count );
                    writer.addLine( "  by", pHistory->findCaller( record._stack ) );
                }
            }
        };
    } // namespace

    SW_DEV_COMMAND( StateChanges, "state.changes", "state.changes [<on|off> [type] | clear]",
                    "Record who changes material values, permutation switches, mesh materials and AI blackboard keys, and which game actions run (previous -> new value), and list the latest. "
                    "type is one of Parameter, Texture, Permutation, Material, Blackboard, Action; without it every type switches",
                    &StateChangeDevCommandsInternal::runStateChanges );
    SW_DEBUG_HUD_SECTION( statechanges, "statechanges", "State changes", StateChangeDevCommandsInternal::kSectionOrder, DebugHUDSectionFlag::None, &StateChangeDevCommandsInternal::writeSection );
} // namespace sw
