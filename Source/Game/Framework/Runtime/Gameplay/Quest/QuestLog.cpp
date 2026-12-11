#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Engine/Console/DebugHUDSectionFormat.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeFqn.h"

#include <utility>

namespace sw
{
    QuestLog::QuestLog()
        : _eventBuffer{}
        , _pCatalog{ nullptr }
        , _actionWorld{}
    {
    }

    void QuestLog::initialize( const QuestCatalog& catalog )
    {
        _pCatalog = &catalog;
        _listProgress.clear();
        _eventBuffer.clear();
    }

    QuestProgress* QuestLog::findProgressMutable( const hashed_string& questID )
    {
        return VectorUtil::findBy<&QuestProgress::_questID>( _listProgress, questID );
    }

    const QuestProgress* QuestLog::findProgress( const hashed_string& questID ) const
    {
        return const_cast<QuestLog*>( this )->findProgressMutable( questID );
    }

    QuestStatus QuestLog::getStatus( const hashed_string& questID ) const
    {
        const QuestProgress* pProgress = findProgress( questID );
        return pProgress != nullptr ? pProgress->_status : QuestStatus::NotStarted;
    }

    const QuestStage* QuestLog::findCurrentStage( const hashed_string& questID ) const
    {
        const QuestProgress* pProgress = findProgress( questID );
        const QuestDef*      pQuest    = _pCatalog != nullptr ? _pCatalog->find( questID ) : nullptr;
        return pProgress != nullptr && pQuest != nullptr ? pQuest->findStage( pProgress->_stageID ) : nullptr;
    }

    template <typename TMatch>
    bool QuestLog::isObjectiveOpenWhere( const hashed_string& questID, const TMatch& matchObjective ) const
    {
        const QuestProgress* pProgress = findProgress( questID );
        const QuestStage*    pStage    = findCurrentStage( questID );
        if ( pProgress == nullptr || pStage == nullptr )
            return false;
        const bool bCountingObjectives = pProgress->_status == QuestStatus::Active && pProgress->_bAwaitingChoice == SW_FALSE;
        if ( bCountingObjectives == false )
            return false;
        for ( size_t index = 0; index < pStage->_listObjective.size(); ++index )
        {
            const QuestObjective& objective = pStage->_listObjective[index];
            if ( matchObjective( objective ) && pProgress->_listCount[index] < objective._count )
                return true;
        }
        return false;
    }

    bool QuestLog::isObjectiveOpen( const hashed_string& questID, const hashed_string& kind, const hashed_string& target ) const
    {
        return isObjectiveOpenWhere( questID, [&]( const QuestObjective& objective )
        { return objective.matches( kind, target ); } );
    }

    bool QuestLog::isTagObjectiveOpen( const hashed_string& questID, const hashed_string& kind, const TagID tag ) const
    {
        return isObjectiveOpenWhere( questID, [&]( const QuestObjective& objective )
        { return objective.matchesTag( kind, tag ); } );
    }

    QuestStartResult QuestLog::evaluateStart( const hashed_string& questID, int32 level ) const
    {
        const QuestDef* pQuest = _pCatalog != nullptr ? _pCatalog->find( questID ) : nullptr;
        if ( pQuest == nullptr )
            return QuestStartResult::UnknownQuest;
        const QuestProgress* pProgress = findProgress( questID );
        if ( pProgress != nullptr && pProgress->_status == QuestStatus::Active )
            return QuestStartResult::AlreadyActive;
        const bool bAlreadyCompleted = pProgress != nullptr && pProgress->_completedCount > 0 && pQuest->_bRepeatable == SW_FALSE;
        if ( bAlreadyCompleted )
            return QuestStartResult::AlreadyDone;
        for ( const hashed_string& requiredID : pQuest->_listRequiredQuest )
        {
            const QuestProgress* pRequired = findProgress( requiredID );
            if ( pRequired == nullptr || pRequired->_completedCount <= 0 )
                return QuestStartResult::RequirementMissing;
        }
        if ( level < pQuest->_requiredLevel )
            return QuestStartResult::LevelTooLow;
        return QuestStartResult::Ok;
    }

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

    QuestStartResult QuestLog::start( const hashed_string& questID, int32 level )
    {
        const QuestStartResult result = evaluateStart( questID, level );
        if ( result != QuestStartResult::Ok )
            return result;
        const QuestDef* pQuest    = _pCatalog->find( questID );
        QuestProgress*  pProgress = findProgressMutable( questID );
        if ( pProgress == nullptr )
        {
            _listProgress.push_back( QuestProgress{} );
            pProgress           = &_listProgress.back();
            pProgress->_questID = questID;
        }
        pProgress->_status = QuestStatus::Active;
        pushEvent( QuestEvent::Kind::Started, *pProgress );
        enterStage( questID, *pQuest, pQuest->_listStage.front()._id, 0 );
        return QuestStartResult::Ok;
    }

    void QuestLog::enterStage( const hashed_string questID, const QuestDef& quest, const hashed_string& stageID, int32 depth )
    {
        QuestProgress* pEntered = findProgressMutable( questID );
        if ( pEntered == nullptr )
            return;
        const QuestStage* pStage = quest.findStage( stageID );
        if ( pStage == nullptr || depth >= kMaxChainedStages )
        {
            pEntered->_status = QuestStatus::Failed; // 데이터가 끊겼으므로 멈추지 않게 실패로 처리한다
            pushEvent( QuestEvent::Kind::Failed, *pEntered );
            return;
        }
        pEntered->_stageID         = stageID;
        pEntered->_stageTime       = 0.0f;
        pEntered->_bAwaitingChoice = SW_FALSE;
        pEntered->_listCount.assign( pStage->_listObjective.size(), 0 );
        const bool bHasReward = pStage->_reward._items.isEmpty() == false || pStage->_reward._values.isEmpty() == false || pStage->_reward._listAction.empty() == false;
        pushEvent( QuestEvent::Kind::StageEntered, *pEntered, nullopt, 0, bHasReward ? &pStage->_reward : nullptr );
        for ( const GameActionCall& call : pStage->_reward._listAction )
        {
            ActionContext context;
            context._world = _actionWorld;
            if ( call.invoke( context ) == ActionResult::Failed )
                SW_LOG_WARNING_ID( "QuestLog.RewardActionFailed", "Quest '%#' stage '%#': reward action '%#' failed", quest._id.c_str(), stageID.c_str(), call.getName() );
        }
        // 보상 동작이 다른 퀘스트를 시작하면 진행 목록이 커져 앞서 찾은 진행이 놓아 준 버퍼를 가리킬 수 있다. 다시 찾는다
        QuestProgress* pProgress = findProgressMutable( questID );
        if ( pProgress == nullptr )
            return;
        QuestProgress& progress = *pProgress;
        if ( pStage->_bFail )
        {
            progress._status = QuestStatus::Failed;
            pushEvent( QuestEvent::Kind::Failed, progress );
            return;
        }
        if ( pStage->_bComplete )
        {
            progress._status = QuestStatus::Completed;
            ++progress._completedCount;
            pushEvent( QuestEvent::Kind::Completed, progress );
            return;
        }
        bool bHasRequired = false;
        for ( const QuestObjective& objective : pStage->_listObjective )
        {
            bHasRequired = bHasRequired || objective._bOptional == SW_FALSE;
        }
        if ( bHasRequired )
            return;
        if ( pStage->_listBranch.empty() == false )
        {
            progress._bAwaitingChoice = SW_TRUE;
            pushEvent( QuestEvent::Kind::AwaitingChoice, progress );
            return;
        }
        if ( pStage->_nextStage.empty() == false )
            enterStage( questID, quest, pStage->_nextStage, depth + 1 );
    }

    void QuestLog::reconcileWithDefinition( QuestProgress& inoutProgress, const QuestDef& quest )
    {
        const QuestStage* pStage = quest.findStage( inoutProgress._stageID );
        if ( pStage == nullptr )
        {
            inoutProgress._listCount.clear();
            inoutProgress._bAwaitingChoice = SW_FALSE;
            if ( inoutProgress._status != QuestStatus::Active )
                return;
            SW_LOG_WARNING_ID( "QuestLog.QuestLogSavedStageNot", "QuestLog: quest '%#' was saved in stage '%#' which no longer exists - failed", quest._id.c_str(), inoutProgress._stageID.c_str() );
            inoutProgress._status = QuestStatus::Failed;
            return;
        }
        inoutProgress._listCount.resize( pStage->_listObjective.size(), 0 );
        for ( size_t index = 0; index < inoutProgress._listCount.size(); ++index )
        {
            inoutProgress._listCount[index] = MathUtil::clamp( inoutProgress._listCount[index], 0, pStage->_listObjective[index]._count );
        }
        if ( pStage->_listBranch.empty() )
            inoutProgress._bAwaitingChoice = SW_FALSE;
    }

    void QuestLog::tryAdvance( QuestProgress& progress )
    {
        const QuestDef*   pQuest = _pCatalog->find( progress._questID );
        const QuestStage* pStage = pQuest != nullptr ? pQuest->findStage( progress._stageID ) : nullptr;
        if ( pStage == nullptr || progress._bAwaitingChoice )
            return;
        for ( size_t index = 0; index < pStage->_listObjective.size(); ++index )
        {
            const QuestObjective& objective = pStage->_listObjective[index];
            if ( objective._bOptional == SW_FALSE && progress._listCount[index] < objective._count )
                return;
        }
        if ( pStage->_listBranch.empty() == false )
        {
            progress._bAwaitingChoice = SW_TRUE;
            pushEvent( QuestEvent::Kind::AwaitingChoice, progress );
            return;
        }
        if ( pStage->_nextStage.empty() == false )
            enterStage( progress._questID, *pQuest, pStage->_nextStage, 0 );
    }

    int32 QuestLog::applyNotify( const hashed_string& kind, const hashed_string& target, const TagID tag, int32 value, bool bAbsolute )
    {
        int32 advancedCount = 0;
        // 단계가 넘어가면서 진행 목록이 바뀌어도 안전하도록 인덱스로 순회한다(보상 동작이 다른 퀘스트를 시작해 목록이 커질 수 있다).
        for ( size_t questIndex = 0; questIndex < _listProgress.size(); ++questIndex )
        {
            QuestProgress& progress = _listProgress[questIndex];
            if ( progress._status != QuestStatus::Active || progress._bAwaitingChoice )
                continue;
            const QuestStage* pStage = findCurrentStage( progress._questID );
            if ( pStage == nullptr )
                continue;
            bool bChanged = false;
            for ( size_t index = 0; index < pStage->_listObjective.size(); ++index )
            {
                const QuestObjective& objective = pStage->_listObjective[index];
                const bool            bMatches  = tag.isValid() ? objective.matchesTag( kind, tag ) : objective.matches( kind, target );
                if ( bMatches == false )
                    continue;
                const int32 before = progress._listCount[index];
                const int32 after  = MathUtil::clamp( bAbsolute ? value : before + value, 0, objective._count );
                if ( after == before )
                    continue;
                progress._listCount[index] = after;
                bChanged                   = true;
                ++advancedCount;
                pushEvent( QuestEvent::Kind::ObjectiveProgress, progress, static_cast<int32>( index ), after );
                if ( after >= objective._count )
                    pushEvent( QuestEvent::Kind::ObjectiveDone, progress, static_cast<int32>( index ), after );
            }
            if ( bChanged )
                tryAdvance( progress );
        }
        return advancedCount;
    }

    int32 QuestLog::notify( const hashed_string& kind, const hashed_string& target, int32 amount )
    {
        return amount > 0 ? applyNotify( kind, target, TagID{}, amount, false ) : 0;
    }

    int32 QuestLog::notifyTag( const hashed_string& kind, const TagID tag, int32 amount )
    {
        return amount > 0 && tag.isValid() ? applyNotify( kind, hashed_string{}, tag, amount, false ) : 0;
    }

    int32 QuestLog::notifyCount( const hashed_string& kind, const hashed_string& target, int32 count )
    {
        return applyNotify( kind, target, TagID{}, count, true );
    }

    bool QuestLog::choose( const hashed_string& questID, const hashed_string& choice )
    {
        QuestProgress* pProgress        = findProgressMutable( questID );
        const bool     bNoPendingChoice = pProgress == nullptr || pProgress->_status != QuestStatus::Active || pProgress->_bAwaitingChoice == SW_FALSE;
        if ( bNoPendingChoice )
            return false;
        const QuestDef*   pQuest = _pCatalog->find( questID );
        const QuestStage* pStage = pQuest->findStage( pProgress->_stageID );
        for ( const QuestBranch& branch : pStage->_listBranch )
        {
            if ( branch._choice == choice )
            {
                enterStage( questID, *pQuest, branch._nextStage, 0 );
                return true;
            }
        }
        return false;
    }

    bool QuestLog::fail( const hashed_string& questID )
    {
        QuestProgress* pProgress = findProgressMutable( questID );
        if ( pProgress == nullptr || pProgress->_status != QuestStatus::Active )
            return false;
        pProgress->_status = QuestStatus::Failed;
        pushEvent( QuestEvent::Kind::Failed, *pProgress );
        return true;
    }

    bool QuestLog::abandon( const hashed_string& questID )
    {
        QuestProgress* pProgress = findProgressMutable( questID );
        if ( pProgress == nullptr || pProgress->_status != QuestStatus::Active )
            return false;
        pProgress->_status = QuestStatus::NotStarted; // 다시 받을 수 있다
        pushEvent( QuestEvent::Kind::Abandoned, *pProgress );
        return true;
    }

    void QuestLog::update( float32 deltaTime )
    {
        for ( QuestProgress& progress : _listProgress )
        {
            if ( progress._status != QuestStatus::Active )
                continue;
            const QuestStage* pStage = findCurrentStage( progress._questID );
            if ( pStage == nullptr || pStage->_timeLimitSeconds <= Duration::zero() )
                continue;
            progress._stageTime += deltaTime;
            if ( progress._stageTime >= pStage->_timeLimitSeconds.toSeconds() )
            {
                progress._status = QuestStatus::Failed;
                pushEvent( QuestEvent::Kind::Failed, progress );
            }
        }
    }

    void QuestLog::collectActive( vector<hashed_string>& outListQuest ) const
    {
        outListQuest.clear();
        for ( const QuestProgress& progress : _listProgress )
        {
            if ( progress._status == QuestStatus::Active )
                outListQuest.push_back( progress._questID );
        }
    }

    void QuestLog::pushEvent( QuestEvent::Kind kind, const QuestProgress& progress, optional<int32> objective, int32 value, const QuestReward* pReward )
    {
        QuestEvent event;
        event._kind      = kind;
        event._questID   = progress._questID;
        event._stageID   = progress._stageID;
        event._objective = std::move( objective );
        event._value     = value;
        event._pReward   = pReward;
        _eventBuffer.push( event );
    }

    void QuestLog::pollEvents( vector<QuestEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    void QuestLog::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 단계 시간 · 완료 횟수의 하한과 상태 열거자는 칸이 지킨다. 정의 대조는 읽은 뒤 처리기(`finishStateRead`)가 한다
    }

    void QuestLog::finishStateRead()
    {
        // 읽은 진행을 지금 카탈로그에 맞춘다 — 리플렉션 밖 일(정의 대조)이다. 일지를 칸으로 든 형식의 상태 읽기도 이 처리기를 탄다
        vector<QuestProgress> listRestored;
        for ( QuestProgress& progress : _listProgress )
        {
            const QuestDef* pQuest = _pCatalog != nullptr ? _pCatalog->find( progress._questID ) : nullptr;
            if ( _pCatalog != nullptr && pQuest == nullptr )
            {
                SW_LOG_WARNING_ID( "QuestLog.QuestLogSavedQuestNot", "QuestLog: saved quest '%#' is not in the catalog - dropped", progress._questID.c_str() );
                continue;
            }
            if ( pQuest != nullptr )
                reconcileWithDefinition( progress, *pQuest );
            listRestored.push_back( std::move( progress ) );
        }
        _listProgress = std::move( listRestored );
        _eventBuffer.clear();
    }

    namespace
    {
        struct QuestLogInternal
        {
            static void finishRead( void* pValue ) { static_cast<QuestLog*>( pValue )->finishStateRead(); }
        };
    } // namespace

    SW_SERIALIZE_POST_READ( sw::QuestLog, QuestLog, &QuestLogInternal::finishRead );
} // namespace sw
