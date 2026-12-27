#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <utility>

namespace sw
{
    QuestLog::QuestLog( const QuestCatalog& catalog )
        : _eventBuffer{}
        , _pCatalog{ &catalog }
        , _actionWorld{}
    {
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

    const QuestStep* QuestLog::findCurrentStage( const hashed_string& questID ) const
    {
        const QuestProgress* pProgress = findProgress( questID );
        return pProgress != nullptr ? findStageOf( *pProgress ) : nullptr;
    }

    const QuestStep* QuestLog::findStageOf( const QuestProgress& progress ) const
    {
        const QuestDef* pQuest = _pCatalog->find( progress._questID );
        return pQuest != nullptr ? pQuest->findStage( progress._stageID ) : nullptr;
    }

    template <typename TMatch>
    bool QuestLog::isObjectiveOpenWhere( const hashed_string& questID, const TMatch& matchObjective ) const
    {
        const QuestProgress* pProgress = findProgress( questID );
        const QuestStep*     pStage    = pProgress != nullptr ? findStageOf( *pProgress ) : nullptr;
        if ( pStage == nullptr )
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

    bool QuestLog::isObjectiveOpen( const hashed_string& questID, const hashed_string& type, const hashed_string& target ) const
    {
        return isObjectiveOpenWhere( questID, [&]( const QuestObjective& objective )
        { return objective.matches( type, target ); } );
    }

    bool QuestLog::isTagObjectiveOpen( const hashed_string& questID, const hashed_string& type, const TagID tag ) const
    {
        return isObjectiveOpenWhere( questID, [&]( const QuestObjective& objective )
        { return objective.matchesTag( type, tag ); } );
    }

    QuestStartResult QuestLog::evaluateStart( const hashed_string& questID, int32 level ) const
    {
        const QuestDef* pQuest = _pCatalog->find( questID );
        if ( pQuest == nullptr )
            return QuestStartResult::UnknownQuest;
        const QuestProgress* pProgress = findProgress( questID );
        if ( pProgress != nullptr && pProgress->_status == QuestStatus::Active )
            return QuestStartResult::AlreadyActive;
        const bool bAlreadyCompleted = pProgress != nullptr && pProgress->_completedCount > 0 && pQuest->_bRepeatable == SW_FALSE;
        if ( bAlreadyCompleted )
            return QuestStartResult::AlreadyDone;
        // 재도전 정책은 실패에만 걸린다. 포기는 `NotStarted` 라 여기에 닿지 않는다
        const bool bFailed = pProgress != nullptr && pProgress->_status == QuestStatus::Failed && pProgress->_failedCount > 0;
        if ( bFailed && pQuest->_retryPolicy == QuestRetryPolicy::Never )
            return QuestStartResult::RetryForbidden;
        if ( bFailed && pProgress->_retryWait > 0.0f )
            return QuestStartResult::RetryPending;
        for ( const hashed_string& requiredID : pQuest->_listRequiredQuest )
        {
            const QuestProgress* pRequired = findProgress( requiredID );
            if ( pRequired == nullptr || pRequired->_completedCount <= 0 )
                return QuestStartResult::RequirementMissing;
        }
        for ( const hashed_string& requiredID : pQuest->_listRequiredFailedQuest )
        {
            const QuestProgress* pRequired = findProgress( requiredID );
            if ( pRequired == nullptr || pRequired->_failedCount <= 0 )
                return QuestStartResult::RequirementMissing;
        }
        if ( level < pQuest->_requiredLevel )
            return QuestStartResult::LevelTooLow;
        return QuestStartResult::Ok;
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
        // 실패 뒤의 재도전이면 체크포인트 단계부터, 아니면 첫 단계부터
        const bool          bResume    = pProgress->_status == QuestStatus::Failed && pProgress->_checkpointStageID.empty() == false;
        const hashed_string firstStage = bResume ? pProgress->_checkpointStageID : pQuest->_listStage.front()._id;
        if ( bResume == false )
            pProgress->_checkpointStageID = hashed_string{};
        pProgress->_status = QuestStatus::Active;
        pushEvent( QuestEvent::Type::Started, *pProgress );
        enterStage( questID, *pQuest, firstStage, 0 );
        return QuestStartResult::Ok;
    }

    void QuestLog::enterStage( const hashed_string questID, const QuestDef& quest, const hashed_string& stageID, int32 depth )
    {
        QuestProgress* pEntered = findProgressMutable( questID );
        if ( pEntered == nullptr )
            return;
        const QuestStep* pStage = quest.findStage( stageID );
        if ( pStage == nullptr || depth >= kMaxChainedStages )
        {
            markFailed( questID ); // 데이터가 끊겼으므로 멈추지 않게 실패로 처리한다
            return;
        }
        pEntered->_stageID         = stageID;
        pEntered->_stageTime       = 0.0f;
        pEntered->_bAwaitingChoice = SW_FALSE;
        pEntered->_listCount.assign( pStage->_listObjective.size(), 0 );
        if ( pStage->_bCheckpoint )
            pEntered->_checkpointStageID = stageID;
        pushEvent( QuestEvent::Type::StageEntered, *pEntered, nullopt, 0, pStage->_reward.isEmpty() ? nullptr : &pStage->_reward );
        invokeActions( pStage->_reward, questID, stageID );
        // 보상 동작이 다른 퀘스트를 시작하면 진행 목록이 커져 앞서 찾은 진행이 놓아 준 버퍼를 가리킬 수 있다. 다시 찾는다
        QuestProgress* pProgress = findProgressMutable( questID );
        if ( pProgress == nullptr )
            return;
        QuestProgress& progress = *pProgress;
        if ( pStage->_bFail )
        {
            markFailed( questID );
            return;
        }
        if ( pStage->_bComplete )
        {
            progress._status = QuestStatus::Completed;
            ++progress._completedCount;
            pushEvent( QuestEvent::Type::Completed, progress );
            return;
        }
        tryAdvance( progress, depth + 1 ); // 필수 목표가 없는 단계는 들어서자마자 넘어간다(목표 수는 1 이상이라 새 단계의 필수 목표는 아직 끝나지 않았다)
    }

    void QuestLog::invokeActions( const QuestReward& reward, const hashed_string& questID, const hashed_string& stageID )
    {
        for ( const GameActionCall& call : reward._listAction )
        {
            ActionContext context;
            context._world = _actionWorld;
            if ( call.invoke( context ) == ActionResult::Failed )
                SW_LOG_WARNING_ID( "QuestLog.RewardActionFailed", "Quest '%#' stage '%#': reward action '%#' failed", questID.c_str(), stageID.c_str(), call.getName() );
        }
    }

    void QuestLog::markFailed( const hashed_string questID )
    {
        QuestProgress* pProgress = findProgressMutable( questID );
        if ( pProgress == nullptr || pProgress->_status != QuestStatus::Active )
            return;
        const QuestDef* pQuest = _pCatalog->find( questID );
        pProgress->_status     = QuestStatus::Failed;
        ++pProgress->_failedCount;
        pProgress->_retryWait       = pQuest != nullptr ? static_cast<float32>( pQuest->_retryDelay.toSeconds() ) : 0.0f;
        const hashed_string stageID = pProgress->_stageID;
        pushEvent( QuestEvent::Type::Failed, *pProgress );
        if ( pQuest != nullptr )
            invokeActions( pQuest->_failure, questID, stageID ); // 여기서 진행 목록이 커질 수 있다 — pProgress 를 더 쓰지 않는다
    }

    void QuestLog::reconcileWithDefinition( QuestProgress& inoutProgress, const QuestDef& quest )
    {
        if ( inoutProgress._checkpointStageID.empty() == false && quest.findStage( inoutProgress._checkpointStageID ) == nullptr )
            inoutProgress._checkpointStageID = hashed_string{}; // 지워진 체크포인트면 처음부터 다시 한다
        const QuestStep* pStage = quest.findStage( inoutProgress._stageID );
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

    void QuestLog::tryAdvance( QuestProgress& progress, int32 depth )
    {
        const QuestDef*  pQuest = _pCatalog->find( progress._questID );
        const QuestStep* pStage = pQuest != nullptr ? pQuest->findStage( progress._stageID ) : nullptr;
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
            pushEvent( QuestEvent::Type::AwaitingChoice, progress );
            return;
        }
        if ( pStage->_nextStage.empty() == false )
            enterStage( progress._questID, *pQuest, pStage->_nextStage, depth );
    }

    int32 QuestLog::applyNotify( const hashed_string& questID, const hashed_string& type, const hashed_string& target, const TagID tag, int32 value, bool bAbsolute )
    {
        int32 advancedCount = 0;
        // 단계가 넘어가면서 진행 목록이 바뀌어도 안전하도록 인덱스로 순회한다(보상 동작이 다른 퀘스트를 시작해 목록이 커질 수 있다).
        // NOLINTNEXTLINE(modernize-loop-convert): 위 주석대로 `tryAdvance` 의 보상 동작이 목록을 키울 수 있다
        for ( size_t questIndex = 0; questIndex < _listProgress.size(); ++questIndex )
        {
            QuestProgress& progress     = _listProgress[questIndex];
            const bool     bOtherQuest  = questID.empty() == false && progress._questID != questID;
            const bool     bNotCounting = progress._status != QuestStatus::Active || progress._bAwaitingChoice;
            if ( bOtherQuest || bNotCounting )
                continue;
            const QuestStep* pStage = findStageOf( progress );
            if ( pStage == nullptr )
                continue;
            bool bChanged = false;
            for ( size_t index = 0; index < pStage->_listObjective.size(); ++index )
            {
                const QuestObjective& objective = pStage->_listObjective[index];
                const bool            bMatches  = tag.isValid() ? objective.matchesTag( type, tag ) : objective.matches( type, target );
                if ( bMatches == false )
                    continue;
                const int32 before = progress._listCount[index];
                const int64 wanted = bAbsolute ? static_cast<int64>( value ) : static_cast<int64>( before ) + value; // 보상이 int32 끝값까지 알린다 — 더하기가 넘치지 않게
                const int32 after  = static_cast<int32>( MathUtil::clamp<int64>( wanted, 0, objective._count ) );
                if ( after == before )
                    continue;
                progress._listCount[index] = after;
                bChanged                   = true;
                ++advancedCount;
                pushEvent( QuestEvent::Type::ObjectiveProgress, progress, static_cast<int32>( index ), after );
                if ( after >= objective._count )
                    pushEvent( QuestEvent::Type::ObjectiveDone, progress, static_cast<int32>( index ), after );
            }
            if ( bChanged )
                tryAdvance( progress, 0 );
        }
        return advancedCount;
    }

    int32 QuestLog::notify( const hashed_string& type, const hashed_string& target, int32 amount )
    {
        return amount > 0 ? applyNotify( hashed_string{}, type, target, TagID{}, amount, false ) : 0;
    }

    int32 QuestLog::notifyQuest( const hashed_string& questID, const hashed_string& type, const hashed_string& target, int32 amount )
    {
        return amount > 0 && questID.empty() == false ? applyNotify( questID, type, target, TagID{}, amount, false ) : 0;
    }

    int32 QuestLog::notifyTag( const hashed_string& type, const TagID tag, int32 amount )
    {
        return amount > 0 && tag.isValid() ? applyNotify( hashed_string{}, type, hashed_string{}, tag, amount, false ) : 0;
    }

    int32 QuestLog::notifyCount( const hashed_string& type, const hashed_string& target, int32 count )
    {
        return applyNotify( hashed_string{}, type, target, TagID{}, count, true );
    }

    bool QuestLog::choose( const hashed_string& questID, const hashed_string& choice )
    {
        QuestProgress* pProgress        = findProgressMutable( questID );
        const bool     bNoPendingChoice = pProgress == nullptr || pProgress->_status != QuestStatus::Active || pProgress->_bAwaitingChoice == SW_FALSE;
        if ( bNoPendingChoice )
            return false;
        // 빈 카탈로그의 일지(허브의 `_bOpenAtBeginPlay`)는 읽은 진행을 대조 없이 들고 있다 — 선택 대기로 읽힌 퀘스트에 정의가 없을 수 있다.
        const QuestDef*  pQuest = _pCatalog->find( questID );
        const QuestStep* pStage = pQuest != nullptr ? pQuest->findStage( pProgress->_stageID ) : nullptr;
        if ( pStage == nullptr )
            return false;
        const QuestBranch* pBranch = VectorUtil::findBy<&QuestBranch::_choice>( pStage->_listBranch, choice );
        if ( pBranch == nullptr )
            return false;
        enterStage( questID, *pQuest, pBranch->_nextStage, 0 );
        return true;
    }

    bool QuestLog::fail( const hashed_string& questID )
    {
        if ( getStatus( questID ) != QuestStatus::Active )
            return false;
        markFailed( questID );
        return true;
    }

    bool QuestLog::abandon( const hashed_string& questID )
    {
        QuestProgress* pProgress = findProgressMutable( questID );
        if ( pProgress == nullptr || pProgress->_status != QuestStatus::Active )
            return false;
        pProgress->_status = QuestStatus::NotStarted; // 다시 받을 수 있다
        pushEvent( QuestEvent::Type::Abandoned, *pProgress );
        return true;
    }

    void QuestLog::update( float32 deltaTime )
    {
        if ( advanceTime( deltaTime ) )
            failExpired();
    }

    bool QuestLog::advanceTime( float32 deltaTime )
    {
        bool bExpired = false;
        for ( QuestProgress& progress : _listProgress )
        {
            if ( progress._status == QuestStatus::Failed )
                progress._retryWait = MathUtil::max( progress._retryWait - deltaTime, 0.0f );
            if ( progress._status != QuestStatus::Active )
                continue;
            const QuestStep* pStage = findStageOf( progress );
            if ( pStage == nullptr || pStage->_timeLimit <= Duration::zero() )
                continue;
            progress._stageTime += deltaTime;
            bExpired = bExpired || progress._stageTime >= pStage->_timeLimit.toSeconds();
        }
        return bExpired;
    }

    void QuestLog::failExpired()
    {
        // 실패 동작이 다른 퀘스트를 시작하면 목록이 커진다 — 인덱스로 돈다
        // NOLINTNEXTLINE(modernize-loop-convert): 위 주석대로 `markFailed` 의 실패 동작이 목록을 키울 수 있다
        for ( size_t index = 0; index < _listProgress.size(); ++index )
        {
            const QuestProgress& progress = _listProgress[index];
            if ( progress._status != QuestStatus::Active )
                continue;
            const QuestStep* pStage = findStageOf( progress );
            const bool       bTimed = pStage != nullptr && pStage->_timeLimit > Duration::zero();
            if ( bTimed && progress._stageTime >= pStage->_timeLimit.toSeconds() )
                markFailed( progress._questID );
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

    void QuestLog::pushEvent( QuestEvent::Type type, const QuestProgress& progress, optional<int32> objective, int32 value, const QuestReward* pReward )
    {
        QuestEvent event;
        event._type      = type;
        event._questID   = progress._questID;
        event._stageID   = progress._stageID;
        event._objective = std::move( objective );
        event._value     = value;
        event._pReward   = pReward;
        _eventBuffer.push( event );
    }

    void QuestLog::pollEvents( vector<QuestEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void QuestLog::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 단계 시간 · 완료 횟수의 하한과 상태 열거자는 칸이 지킨다. 정의 대조는 읽은 뒤 처리기(`finishStateRead`)가 한다
    }

    void QuestLog::validateRead( ValidationContext& context ) const
    {
        if ( VectorUtil::containsBy<&QuestProgress::_questID>( _listProgress, hashed_string{} ) )
            context.addError( "퀘스트 일지에 id 없는 진행이 있다" );
        if ( VectorUtil::findDuplicateBy<&QuestProgress::_questID>( _listProgress ) != nullptr )
            context.addError( "퀘스트 일지에 같은 퀘스트가 둘 있다" );
    }

    void QuestLog::finishStateRead()
    {
        // 읽은 진행을 지금 카탈로그에 맞춘다 — 리플렉션 밖 일(정의 대조)이다. 일지를 칸으로 든 형식의 상태 읽기도 이 처리기를 탄다
        const bool            bHasDefinitions = _pCatalog->isEmpty() == false; // 정의 없이 연 허브는 다른 게임이 남긴 진행을 지우지 않는다
        vector<QuestProgress> listRestored;
        for ( QuestProgress& progress : _listProgress )
        {
            const QuestDef* pQuest = _pCatalog->find( progress._questID );
            if ( bHasDefinitions && pQuest == nullptr )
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

    SW_SERIALIZE_POST_READ( sw::QuestLog, QuestLog, &sw::QuestLog::finishStateRead );
} // namespace sw
