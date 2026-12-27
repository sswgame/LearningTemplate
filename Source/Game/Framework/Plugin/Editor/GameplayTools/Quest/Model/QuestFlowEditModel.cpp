#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Quest/Model/QuestFlowEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct QuestFlowEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 로더(`QuestCatalog::loadQuest`, `QuestStep` · `QuestBranch` 의 PROPERTY 이름)가 읽는 철자다.
            static constexpr const utf8* kQuestElement        = "Quest";
            static constexpr const utf8* kStageElement        = "Stage";
            static constexpr const utf8* kBranchElement       = "Branch";
            static constexpr const utf8* kIDAttribute         = "id";
            static constexpr const utf8* kNextAttribute       = "next";
            static constexpr const utf8* kChoiceAttribute     = "choice";
            static constexpr const utf8* kTextAttribute       = "text";
            static constexpr const utf8* kTimeAttribute       = "time";
            static constexpr const utf8* kCompleteAttribute   = "complete";
            static constexpr const utf8* kFailAttribute       = "fail";
            static constexpr const utf8* kCheckpointAttribute = "checkpoint";
            static constexpr const utf8* kRetryAttribute      = "retry";
            static constexpr const utf8* kRetryDelayAttribute = "retryDelay";
            static constexpr const utf8* kTrueText            = "true";

            /** @brief 퀘스트에서 id 가 @p id 인 단계의 번호입니다. 없으면 비어 있습니다. */
            static optional<uint32> findStageIndex( const QuestRow& quest, string_view id )
            {
                return VectorUtil::findIndexIf<uint32>( quest._stageList, [id]( const QuestStageRow& stage )
                { return string_view( stage._id ) == id; } );
            }

            /** @brief 뺄 단계 @p stage 에서 다음 단계를 따라가 처음 만나는 남는 단계입니다. 흐름이 끊기거나 뺄 단계끼리 돌면 비어 있습니다. */
            static optional<uint32> findRemainingNext( const QuestRow& quest, const vector<uint32>& removedList, uint32 stage )
            {
                optional<uint32> next{ stage };
                for ( size_t step = 0; step <= removedList.size(); ++step )
                {
                    if ( next.has_value() == false || VectorUtil::contains( removedList, *next ) == false )
                        return next;
                    next = quest._stageList[*next]._next;
                }
                return nullopt;
            }

            /** @brief @p excludedList 를 뺀 단계 가운데 재도전 표시가 있으면 true 입니다. 없으면 퀘스트의 `retry="Checkpoint"` 도 있을 수 없다(로더의 규칙). */
            static bool hasCheckpointExcept( const QuestRow& quest, const vector<uint32>& excludedList )
            {
                for ( uint32 stage = 0; stage < static_cast<uint32>( quest._stageList.size() ); ++stage )
                {
                    if ( quest._stageList[stage]._bCheckpoint && VectorUtil::contains( excludedList, stage ) == false )
                        return true;
                }
                return false;
            }

            static string makeObjectiveText( const QuestObjective& objective )
            {
                // 이름 · 아이템 · 태그 대상 가운데 하나만 있다(로더의 규칙). 태그는 번호라 "tag" 로만 적는다.
                const utf8*                              pTarget = objective._tag.isValid() ? "tag" : objective.getTargetName().c_str();
                StringBuilder<constant::buffer::kMax128> text;
                text.appendFormat( "%# %# x%#", objective._kind.c_str(), pTarget, objective._count );
                return text.toString();
            }
        };
    } // namespace

    QuestFlowEditModel::QuestFlowEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogDomainEditModel{ stack, QuestCatalog::kAssetType, std::move( readInteraction ) }
        , _catalog{}
        , _quests{}
    {
    }

    bool QuestFlowEditModel::loadRuntime( string_view text )
    {
        return _catalog.loadFromDetachedText( text, getSession().getKindLabel() );
    }

    void QuestFlowEditModel::rebuildRows()
    {
        using Internal = QuestFlowEditModelInternal;
        _quests.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         questElements;
        vector<int32>         stageElements;
        vector<int32>         branchElements;
        collectChildren( parsed.getRootIndex(), Internal::kQuestElement, questElements );
        for ( const int32 questElement : questElements )
        {
            // 값은 런타임이 읽은 것이다(적지 않은 칸의 기본값을 여기서 다시 정하지 않는다). 로더가 읽은 문서라 id 는 표에 하나씩 있다.
            const string_view questID = parsed.getElement( questElement ).getAttributeValue( Internal::kIDAttribute );
            const QuestDef*   pQuest  = _catalog.find( hashed_string( questID ) );
            if ( pQuest == nullptr )
                continue;
            QuestRow quest;
            quest._id          = string( questID );
            quest._element     = questElement;
            quest._retryPolicy = pQuest->_retryPolicy;
            collectChildren( questElement, Internal::kStageElement, stageElements );
            for ( const int32 stageElement : stageElements )
            {
                const string_view stageID = parsed.getElement( stageElement ).getAttributeValue( Internal::kIDAttribute );
                const QuestStep*  pStage  = pQuest->findStage( hashed_string( stageID ) );
                if ( pStage == nullptr )
                    continue;
                QuestStageRow row;
                row._id          = string( stageID );
                row._text        = pStage->_text;
                row._timeLimit   = static_cast<float32>( pStage->_timeLimit.toSeconds() );
                row._element     = stageElement;
                row._bComplete   = pStage->_bComplete;
                row._bFail       = pStage->_bFail;
                row._bCheckpoint = pStage->_bCheckpoint;
                for ( const QuestObjective& objective : pStage->_objectives )
                {
                    row._objectives.push_back( Internal::makeObjectiveText( objective ) );
                }
                quest._stageList.push_back( std::move( row ) );
            }
            // 흐름은 뒤에 적힌 단계도 가리킨다 — 단계를 다 모은 뒤 번호로 푼다
            for ( QuestStageRow& row : quest._stageList )
            {
                row._next = Internal::findStageIndex( quest, parsed.getElement( row._element ).getAttributeValue( Internal::kNextAttribute ) );
                collectChildren( row._element, Internal::kBranchElement, branchElements );
                for ( const int32 branchElement : branchElements )
                {
                    const CatalogXMLElement& element = parsed.getElement( branchElement );
                    QuestBranchRow           branch;
                    branch._choice  = string( element.getAttributeValue( Internal::kChoiceAttribute ) );
                    branch._next    = Internal::findStageIndex( quest, element.getAttributeValue( Internal::kNextAttribute ) );
                    branch._element = branchElement;
                    row._branches.push_back( std::move( branch ) );
                }
            }
            computeDepth( quest );
            _quests.push_back( std::move( quest ) );
        }
    }

    void QuestFlowEditModel::computeDepth( QuestRow& quest )
    {
        if ( quest._stageList.empty() )
            return;
        // 흐름은 앞 단계로 되돌아갈 수 있다(순환) — 가까운 단계부터 넓혀 처음 닿은 걸음 수만 적는다. 퀘스트는 첫 단계에서 시작한다.
        vector<uint32> openList{ 0 };
        quest._stageList[0]._bReachable = true;
        const auto open                 = [&quest, &openList]( const optional<uint32>& next, int32 depth )
        {
            if ( next.has_value() == false || quest._stageList[*next]._bReachable )
                return;
            quest._stageList[*next]._bReachable = true;
            quest._stageList[*next]._depth      = depth;
            openList.push_back( *next );
        };
        // NOLINTNEXTLINE(modernize-loop-convert): 도는 동안 `open` 이 openList 뒤에 붙인다(너비 우선 큐) — 범위 for 는 반복자가 무효가 된다
        for ( size_t index = 0; index < openList.size(); ++index )
        {
            const QuestStageRow& stage = quest._stageList[openList[index]];
            open( stage._next, stage._depth + 1 );
            for ( const QuestBranchRow& branch : stage._branches )
            {
                open( branch._next, stage._depth + 1 );
            }
        }
    }

    const QuestStageRow* QuestFlowEditModel::findStage( uint32 quest, uint32 stage ) const
    {
        const bool bKnown = quest < _quests.size() && stage < _quests[quest]._stageList.size();
        return bKnown ? &_quests[quest]._stageList[stage] : nullptr;
    }

    optional<uint32> QuestFlowEditModel::addStage( uint32 quest )
    {
        using Internal = QuestFlowEditModelInternal;
        if ( quest >= _quests.size() )
            return nullopt;
        const QuestRow&                        row = _quests[quest];
        fixed_string<constant::buffer::kMax32> id;
        for ( size_t number = row._stageList.size() + 1;; ++number )
        {
            formatstring( id, "stage%#", number );
            if ( Internal::findStageIndex( row, id.c_str() ).has_value() == false )
                break;
        }
        // 다음 단계도 끝 표시도 없는 단계는 로더가 경고한다 — 완료 단계로 두고 이은 뒤 고친다
        const bool bAdded = addElement( row._element, Internal::kStageElement,
                                        {
                                            CatalogXMLNewAttribute{      Internal::kIDAttribute,          id.c_str()},
                                            CatalogXMLNewAttribute{Internal::kCompleteAttribute, Internal::kTrueText}
        } );
        return bAdded ? Internal::findStageIndex( _quests[quest], id.c_str() ) : nullopt;
    }

    bool QuestFlowEditModel::removeStages( uint32 quest, const vector<uint32>& stages )
    {
        using Internal = QuestFlowEditModelInternal;
        vector<int32> removedElements;
        for ( const uint32 stage : stages )
        {
            const QuestStageRow* pStage = findStage( quest, stage );
            if ( pStage == nullptr )
                return false;
            removedElements.push_back( pStage->_element );
        }
        if ( removedElements.empty() )
            return false;
        const QuestRow&                 row = _quests[quest];
        vector<CatalogElementAttribute> attributes;
        for ( uint32 other = 0; other < static_cast<uint32>( row._stageList.size() ); ++other )
        {
            if ( VectorUtil::contains( stages, other ) )
                continue;
            // 뺀 단계 다음의 남는 단계로 잇되, 그것이 자기 자신이면(둘이 서로를 가리켰다) 제자리를 도는 단계가 되므로 잇지 않는다
            const auto findJoinedID = [&row, &stages, other]( uint32 removed ) -> optional<string>
            {
                const optional<uint32> joined = Internal::findRemainingNext( row, stages, removed );
                if ( joined.has_value() == false || *joined == other )
                    return nullopt;
                return row._stageList[*joined]._id;
            };
            const QuestStageRow& left = row._stageList[other];
            if ( left._next.has_value() && VectorUtil::contains( stages, *left._next ) )
                attributes.push_back( CatalogElementAttribute{ left._element, Internal::kNextAttribute, findJoinedID( *left._next ) } );
            for ( const QuestBranchRow& branch : left._branches )
            {
                if ( branch._next.has_value() == false || VectorUtil::contains( stages, *branch._next ) == false )
                    continue;
                optional<string> joinedID = findJoinedID( *branch._next );
                if ( joinedID.has_value() )
                    attributes.push_back( CatalogElementAttribute{ branch._element, Internal::kNextAttribute, std::move( joinedID ) } );
                else
                    removedElements.push_back( branch._element ); // 선택지는 갈 단계가 있어야 한다
            }
        }
        if ( row._retryPolicy == QuestRetryPolicy::Checkpoint && Internal::hasCheckpointExcept( row, stages ) == false )
            attributes.push_back( CatalogElementAttribute{ row._element, Internal::kRetryAttribute, nullopt } );
        return editElements( attributes, std::move( removedElements ) );
    }

    bool QuestFlowEditModel::setNext( uint32 quest, uint32 stage, uint32 next )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        const QuestStageRow* pNext  = findStage( quest, next );
        if ( pStage == nullptr || pNext == nullptr )
            return false;
        return setText( pStage->_element, QuestFlowEditModelInternal::kNextAttribute, pNext->_id );
    }

    bool QuestFlowEditModel::addBranch( uint32 quest, uint32 stage, uint32 next )
    {
        using Internal              = QuestFlowEditModelInternal;
        const QuestStageRow* pStage = findStage( quest, stage );
        const QuestStageRow* pNext  = findStage( quest, next );
        if ( pStage == nullptr || pNext == nullptr )
            return false;
        fixed_string<constant::buffer::kMax32> choice;
        for ( size_t number = pStage->_branches.size() + 1;; ++number )
        {
            formatstring( choice, "choice%#", number );
            const bool bUsed = VectorUtil::findIndexIf( pStage->_branches, [&choice]( const QuestBranchRow& branch )
            { return string_view( branch._choice ) == string_view( choice.c_str() ); } )
                                   .has_value();
            if ( bUsed == false )
                break;
        }
        return addElement( pStage->_element, Internal::kBranchElement,
                           {
                               CatalogXMLNewAttribute{Internal::kChoiceAttribute, choice.c_str()},
                               CatalogXMLNewAttribute{  Internal::kNextAttribute,     pNext->_id}
        } );
    }

    bool QuestFlowEditModel::removeLinks( uint32 quest, const vector<QuestFlowLink>& links )
    {
        vector<CatalogElementAttribute> attributes;
        vector<int32>                   removedElements;
        for ( const QuestFlowLink& link : links )
        {
            const QuestStageRow* pStage = findStage( quest, link._stage );
            if ( pStage == nullptr )
                return false;
            const bool bKnown = link._branch.has_value() ? *link._branch < pStage->_branches.size() : pStage->_next.has_value();
            if ( bKnown == false )
                return false;
            if ( link._branch.has_value() )
                removedElements.push_back( pStage->_branches[*link._branch]._element );
            else
                attributes.push_back( CatalogElementAttribute{ pStage->_element, QuestFlowEditModelInternal::kNextAttribute, nullopt } );
        }
        return links.empty() == false && editElements( attributes, std::move( removedElements ) );
    }

    bool QuestFlowEditModel::setBranchNext( uint32 quest, uint32 stage, uint32 branch, uint32 next )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        const QuestStageRow* pNext  = findStage( quest, next );
        if ( pStage == nullptr || pNext == nullptr )
            return false;
        return branch < pStage->_branches.size() && setText( pStage->_branches[branch]._element, QuestFlowEditModelInternal::kNextAttribute, pNext->_id );
    }

    bool QuestFlowEditModel::setBranchChoice( uint32 quest, uint32 stage, uint32 branch, string_view choice )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        if ( pStage == nullptr || branch >= pStage->_branches.size() )
            return false;
        return setText( pStage->_branches[branch]._element, QuestFlowEditModelInternal::kChoiceAttribute, choice );
    }

    bool QuestFlowEditModel::setStageText( uint32 quest, uint32 stage, string_view text )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        return pStage != nullptr && setText( pStage->_element, QuestFlowEditModelInternal::kTextAttribute, text );
    }

    bool QuestFlowEditModel::setStageTimeLimit( uint32 quest, uint32 stage, float32 seconds )
    {
        using Internal              = QuestFlowEditModelInternal;
        const QuestStageRow* pStage = findStage( quest, stage );
        if ( pStage == nullptr )
            return false;
        return setText( pStage->_element, Internal::kTimeAttribute, seconds == 0.0f ? string{} : makeNumber( Internal::kTimeAttribute, seconds )._value );
    }

    bool QuestFlowEditModel::setStageFlag( uint32 quest, uint32 stage, string_view attribute, bool bValue )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        return pStage != nullptr && setText( pStage->_element, attribute, bValue ? string_view( QuestFlowEditModelInternal::kTrueText ) : string_view{} );
    }

    bool QuestFlowEditModel::setStageComplete( uint32 quest, uint32 stage, bool bComplete )
    {
        return setStageFlag( quest, stage, QuestFlowEditModelInternal::kCompleteAttribute, bComplete );
    }

    bool QuestFlowEditModel::setStageFail( uint32 quest, uint32 stage, bool bFail )
    {
        return setStageFlag( quest, stage, QuestFlowEditModelInternal::kFailAttribute, bFail );
    }

    bool QuestFlowEditModel::setStageCheckpoint( uint32 quest, uint32 stage, bool bCheckpoint )
    {
        using Internal              = QuestFlowEditModelInternal;
        const QuestStageRow* pStage = findStage( quest, stage );
        if ( pStage == nullptr || pStage->_bCheckpoint == bCheckpoint )
            return false;
        const QuestRow&                 row = _quests[quest];
        vector<CatalogElementAttribute> attributes;
        CatalogElementAttribute         checkpoint{ pStage->_element, Internal::kCheckpointAttribute, nullopt };
        CatalogElementAttribute         retry{ row._element, Internal::kRetryAttribute, nullopt };
        if ( bCheckpoint )
        {
            checkpoint._value = string( Internal::kTrueText );
            retry._value      = string( getEnumName( QuestRetryPolicy::Checkpoint ) );
        }
        attributes.push_back( std::move( checkpoint ) );
        if ( Internal::hasCheckpointExcept( row, { stage } ) == false )
        {
            if ( row._retryPolicy == QuestRetryPolicy::Delayed )
                attributes.push_back( CatalogElementAttribute{ row._element, Internal::kRetryDelayAttribute, nullopt } ); // 기다리는 시간은 `Delayed` 만 받는다
            attributes.push_back( std::move( retry ) );
        }
        return editElements( attributes, {} );
    }
} // namespace sw::editor
