/**
 * @file MaterialChangeDevCommands.cpp
 * @brief 머티리얼 변경 기록의 개발 명령 `material.changes` 입니다 — 켜고 끄고, 누가 무엇을 무엇으로 바꿨는지 줄로 냅니다.
 */
#include "pch.h"

#include "Dev/Tools/Client/Render/MaterialChangeHistorySubsystem.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct MaterialChangeDevCommandsInternal
        {
            static constexpr size_t kMaxReplyRecords = 32; ///< 답에 적는 줄 수(나머지는 수만 적는다)

            static DevCommandReply describeRecords( const MaterialChangeHistorySubsystem& history )
            {
                vector<MaterialChangeHistorySubsystem::Record> listRecord;
                history.copyRecords( listRecord );
                DevCommandReply reply = DevCommandReply::okFormat( "material change recording %#, %# changed places", history.isRecording() ? "on" : "off", static_cast<uint32>( listRecord.size() ) );
                for ( size_t index = 0; index < listRecord.size() && index < kMaxReplyRecords; ++index )
                {
                    const MaterialChangeHistorySubsystem::Record& record = listRecord[index];
                    reply.appendFormat( "\n%# %# %#: '%#' -> '%#' x%# by %#", EnumNameCache::getEnumName( record._type ), record._ownerName.c_str(), record._name.c_str(), record._previous.c_str(), record._current.c_str(),
                                        record._count, history.findCaller( record._stack ).c_str() );
                }
                return reply;
            }

            static DevCommandResult runMaterialChanges( const vector<string>& listArgument )
            {
                MaterialChangeHistorySubsystem* const pHistory = engine::EngineScopeUtil::findSubsystem<MaterialChangeHistorySubsystem>();
                if ( pHistory == nullptr )
                    return DevCommandFailure::make( "no material change history in this process" );
                bool bRecording = false;
                if ( listArgument.empty() )
                    return describeRecords( *pHistory );
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                if ( listArgument[0] == "clear" )
                    pHistory->clear();
                else if ( DevCommandRegistrySubsystem::readOptionalBoolArgument( listArgument, 0, bRecording ) )
                    pHistory->setRecording( bRecording );
                else
                    return DevCommandFailure::invalidArguments();
                return describeRecords( *pHistory );
            }
        };
    } // namespace

    SW_DEV_COMMAND( MaterialChanges, "material.changes", "material.changes [on|off|clear]",
                    "Record who changes material parameters, textures, permutation switches and mesh materials at runtime (previous -> new value) and list the latest changes",
                    &MaterialChangeDevCommandsInternal::runMaterialChanges );
} // namespace sw
