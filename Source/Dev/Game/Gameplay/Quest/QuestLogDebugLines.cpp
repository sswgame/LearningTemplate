#include "pch.h"

#include "Dev/Game/Gameplay/Quest/QuestLogDebugLines.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/Console/DebugHUDSectionFormat.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    void QuestLogDebugLines::write( DebugHUDSectionWriter& writer, const QuestLog& log, int32 playerLevel, uint32 maxLines )
    {
        const QuestCatalog* const pCatalog = log.getCatalog();
        if ( pCatalog == nullptr )
            return;
        uint32     lineCount = 0;
        uint32     skipped   = 0;
        const auto add       = [&]( string_view label, string_view value )
        {
            if ( lineCount >= maxLines )
            {
                ++skipped;
                return;
            }
            writer.addLine( label, value );
            ++lineCount;
        };
        // 받은 퀘스트를 먼저 적는다. 일지에서 진행은 카탈로그에 있는 퀘스트만 남는다(읽을 때 없는 것은 버린다).
        for ( const QuestDef& quest : pCatalog->getAll() )
        {
            const QuestProgress* const pProgress = log.findProgress( quest._id );
            if ( pProgress == nullptr )
                continue;
            const QuestProgress& progress = *pProgress;
            if ( progress._status != QuestStatus::Active )
            {
                fixed_string<constant::buffer::kMax128> status;
                status.assignFormatTruncated( "%# x%#", getEnumName( progress._status ), progress._completedCount );
                add( progress._questID.c_str(), status.view() );
                continue;
            }
            const QuestStage* const                  pStage = quest.findStage( progress._stageID );
            StringBuilder<constant::buffer::kMax256> state;
            state.appendFormat( "Active stage %# t=%#s", progress._stageID.c_str(), static_cast<int32>( progress._stageTime ) );
            if ( pStage != nullptr && pStage->_timeLimitSeconds > Duration::zero() )
                state.appendFormat( "/%#s", static_cast<int32>( pStage->_timeLimitSeconds.toSeconds() ) );
            if ( progress._bAwaitingChoice == SW_TRUE )
                state.append( " (awaiting choice)" );
            add( progress._questID.c_str(), state.view() );
            if ( pStage == nullptr )
                continue;
            for ( size_t index = 0; index < pStage->_listObjective.size() && index < progress._listCount.size(); ++index )
            {
                const QuestObjective&                  objective = pStage->_listObjective[index];
                const int32                            count     = progress._listCount[index];
                fixed_string<constant::buffer::kMax64> value;
                value.assignFormatTruncated( "%#/%#%#", count, objective._count, count >= objective._count ? " done" : ( objective._bOptional ? " optional" : "" ) );
                fixed_string<constant::buffer::kMax256> label;
                label.assignFormatTruncated( "  %# %#", objective._kind.c_str(), objective._tag.isValid() ? objective._tag.getString() : objective._target.c_str() );
                add( label.view(), value.view() );
            }
        }
        // 받지 않은 퀘스트는 "왜 못 받나" 를 적는다 — 빠진 선행 퀘스트의 이름까지(판정은 evaluateStart 와 같은 순서).
        for ( const QuestDef& quest : pCatalog->getAll() )
        {
            if ( log.findProgress( quest._id ) != nullptr )
                continue;
            const QuestStartResult                   result = log.evaluateStart( quest._id, playerLevel );
            StringBuilder<constant::buffer::kMax256> text;
            if ( result == QuestStartResult::Ok )
            {
                text.append( "available" );
                if ( quest._requiredLevel > 0 )
                    text.appendFormat( " (level %#+)", quest._requiredLevel );
            }
            else
            {
                text.appendFormat( "locked: %#", getEnumName( result ) );
                if ( result == QuestStartResult::RequirementMissing )
                {
                    for ( const hashed_string& requiredID : quest._listRequiredQuest )
                    {
                        const QuestProgress* pRequired = log.findProgress( requiredID );
                        if ( pRequired == nullptr || pRequired->_completedCount <= 0 )
                        {
                            text.appendFormat( " (%#)", requiredID.c_str() );
                            break;
                        }
                    }
                }
                else if ( result == QuestStartResult::LevelTooLow )
                {
                    text.appendFormat( " (needs %#)", quest._requiredLevel );
                }
            }
            add( quest._id.c_str(), text.view() );
        }
        if ( skipped > 0 )
            writer.addLineFormat( "...", "%# more", skipped );
    }
} // namespace sw
