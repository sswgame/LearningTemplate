/**
 * @file QuestLogDebugLines.cpp
 * @brief `QuestLog::writeDebugLines`(디버그 HUD `quest` 섹션의 줄)입니다. 개발 도구 · 테스트만 불러 `Dev/` 에 두고 배포 구성은 짓지 않는다.
 * @details 줄을 받는 글쓴이(`DebugHUDSectionWriter`)가 개발 전용이다. 멤버라 GameFrameworkDev 로 옮기지 못한다(`AIDirectorDebug.cpp` 와 같다).
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/Console/DebugHUDSectionFormat.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    void QuestLog::writeDebugLines( DebugHUDSectionWriter& writer, int32 playerLevel, uint32 maxLines ) const
    {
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
        for ( const QuestProgress& progress : _listProgress )
        {
            const QuestDef*   pQuest = _pCatalog != nullptr ? _pCatalog->find( progress._questID ) : nullptr;
            const QuestStage* pStage = pQuest != nullptr ? pQuest->findStage( progress._stageID ) : nullptr;
            if ( progress._status != QuestStatus::Active )
            {
                fixed_string<constant::buffer::kMax128> status;
                status.assignFormatTruncated( "%# x%#", getEnumName( progress._status ), progress._completedCount );
                add( progress._questID.c_str(), status.view() );
                continue;
            }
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
        if ( _pCatalog == nullptr )
            return;
        // 받지 않은 퀘스트는 "왜 못 받나" 를 적는다 — 빠진 선행 퀘스트의 이름까지(판정은 evaluateStart 와 같은 순서).
        for ( const QuestDef& quest : _pCatalog->getAll() )
        {
            if ( findProgress( quest._id ) != nullptr )
                continue;
            const QuestStartResult                   result = evaluateStart( quest._id, playerLevel );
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
                        const QuestProgress* pRequired = findProgress( requiredID );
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
