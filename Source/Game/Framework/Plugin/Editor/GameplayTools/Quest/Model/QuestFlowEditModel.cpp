#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Quest/Model/QuestFlowEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct QuestFlowEditModelInternal
        {
            // 원소 이름은 런타임 로더(`QuestCatalog::loadQuest`)가 읽는 철자다.
            static constexpr const utf8* kQuestElement  = "Quest";
            static constexpr const utf8* kStageElement  = "Stage";
            static constexpr const utf8* kBranchElement = "Branch";
            static constexpr const utf8* kTrueText      = "true";

            /** @brief 퀘스트에서 id 가 @p id 인 단계의 번호입니다. 없으면 비어 있습니다. */
            static optional<uint32> findStageIndex( const QuestRow& quest, string_view id )
            {
                return VectorUtil::findIndexIf<uint32>( quest._listStage, [id]( const QuestStageRow& stage )
                { return string_view( stage._id ) == id; } );
            }

            /** @brief 뺄 단계 @p stage 에서 다음 단계를 따라가 처음 만나는 남는 단계입니다. 흐름이 끊기거나 뺄 단계끼리 돌면 비어 있습니다. */
            static optional<uint32> findRemainingNext( const QuestRow& quest, const vector<uint32>& listRemoved, uint32 stage )
            {
                optional<uint32> next{ stage };
                for ( size_t step = 0; step <= listRemoved.size(); ++step )
                {
                    if ( next.has_value() == false || VectorUtil::contains( listRemoved, *next ) == false )
                        return next;
                    next = quest._listStage[*next]._next;
                }
                return nullopt;
            }

            /** @brief @p listExcluded 를 뺀 단계 가운데 재도전 표시가 있으면 true 입니다. 없으면 퀘스트의 `retry="Checkpoint"` 도 있을 수 없다(로더의 규칙). */
            static bool hasCheckpointExcept( const QuestRow& quest, const vector<uint32>& listExcluded )
            {
                for ( uint32 stage = 0; stage < static_cast<uint32>( quest._listStage.size() ); ++stage )
                {
                    if ( quest._listStage[stage]._bCheckpoint && VectorUtil::contains( listExcluded, stage ) == false )
                        return true;
                }
                return false;
            }

            static string makeObjectiveText( const QuestObjective& objective )
            {
                // 이름 · 아이템 · 태그 대상 가운데 하나만 있다(로더의 규칙). 태그는 번호라 "tag" 로만 적는다.
                const utf8*                              pTarget = objective._tag.isValid() ? "tag" : objective.getTargetName().c_str();
                StringBuilder<constant::buffer::kMax128> text;
                text.appendFormat( "%# %# x%#", objective._type.c_str(), pTarget, objective._count );
                return text.toString();
            }
        };
    } // namespace

    QuestFlowEditModel::QuestFlowEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<QuestCatalog>{ stack, std::move( readInteraction ) }
        , _listQuest{}
    {
    }

    void QuestFlowEditModel::rebuildRows()
    {
        using Internal = QuestFlowEditModelInternal;
        _listQuest.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         listQuestElement;
        vector<int32>         listStageElement;
        vector<int32>         listBranchElement;
        collectChildren( parsed.getRootIndex(), Internal::kQuestElement, listQuestElement );
        const string questIDName    = XMLFields::getFieldAttributeName( &QuestDef::_id );
        const string stageIDName    = XMLFields::getFieldAttributeName( &QuestStep::_id );
        const string stageNextName  = XMLFields::getFieldAttributeName( &QuestStep::_nextStage );
        const string choiceName     = XMLFields::getFieldAttributeName( &QuestBranch::_choice );
        const string branchNextName = XMLFields::getFieldAttributeName( &QuestBranch::_nextStage );
        for ( const int32 questElement : listQuestElement )
        {
            // 값은 런타임이 읽은 것이다(적지 않은 칸의 기본값을 여기서 다시 정하지 않는다). 로더가 읽은 문서라 id 는 표에 하나씩 있다.
            const string_view questID = parsed.getElement( questElement ).getAttributeValue( questIDName );
            const QuestDef*   pQuest  = _runtime.find( hashed_string( questID ) );
            if ( pQuest == nullptr )
                continue;
            QuestRow quest;
            quest._id          = string( questID );
            quest._element     = questElement;
            quest._retryPolicy = pQuest->_retryPolicy;
            collectChildren( questElement, Internal::kStageElement, listStageElement );
            for ( const int32 stageElement : listStageElement )
            {
                const string_view stageID = parsed.getElement( stageElement ).getAttributeValue( stageIDName );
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
                for ( const QuestObjective& objective : pStage->_listObjective )
                {
                    row._listObjective.push_back( Internal::makeObjectiveText( objective ) );
                }
                quest._listStage.push_back( std::move( row ) );
            }
            // 흐름은 뒤에 적힌 단계도 가리킨다 — 단계를 다 모은 뒤 번호로 푼다
            for ( QuestStageRow& row : quest._listStage )
            {
                row._next = Internal::findStageIndex( quest, parsed.getElement( row._element ).getAttributeValue( stageNextName ) );
                collectChildren( row._element, Internal::kBranchElement, listBranchElement );
                for ( const int32 branchElement : listBranchElement )
                {
                    const CatalogXMLElement& element = parsed.getElement( branchElement );
                    QuestBranchRow           branch;
                    branch._choice  = string( element.getAttributeValue( choiceName ) );
                    branch._next    = Internal::findStageIndex( quest, element.getAttributeValue( branchNextName ) );
                    branch._element = branchElement;
                    row._listBranch.push_back( std::move( branch ) );
                }
            }
            computeDepth( quest );
            _listQuest.push_back( std::move( quest ) );
        }
    }

    void QuestFlowEditModel::computeDepth( QuestRow& quest )
    {
        if ( quest._listStage.empty() )
            return;
        // 흐름은 앞 단계로 되돌아갈 수 있다(순환) — 가까운 단계부터 넓혀 처음 닿은 걸음 수만 적는다. 퀘스트는 첫 단계에서 시작한다.
        vector<uint32> listOpen{ 0 };
        quest._listStage[0]._bReachable = true;
        const auto open                 = [&quest, &listOpen]( const optional<uint32>& next, int32 depth )
        {
            if ( next.has_value() == false || quest._listStage[*next]._bReachable )
                return;
            quest._listStage[*next]._bReachable = true;
            quest._listStage[*next]._depth      = depth;
            listOpen.push_back( *next );
        };
        // NOLINTNEXTLINE(modernize-loop-convert): 도는 동안 `open` 이 listOpen 뒤에 붙인다(너비 우선 큐) — 범위 for 는 반복자가 무효가 된다
        for ( size_t index = 0; index < listOpen.size(); ++index )
        {
            const QuestStageRow& stage = quest._listStage[listOpen[index]];
            open( stage._next, stage._depth + 1 );
            for ( const QuestBranchRow& branch : stage._listBranch )
            {
                open( branch._next, stage._depth + 1 );
            }
        }
    }

    const QuestStageRow* QuestFlowEditModel::findStage( uint32 quest, uint32 stage ) const
    {
        const bool bKnown = quest < _listQuest.size() && stage < _listQuest[quest]._listStage.size();
        return bKnown ? &_listQuest[quest]._listStage[stage] : nullptr;
    }

    optional<uint32> QuestFlowEditModel::addStage( uint32 quest )
    {
        using Internal = QuestFlowEditModelInternal;
        if ( quest >= _listQuest.size() )
            return nullopt;
        const QuestRow&                        row = _listQuest[quest];
        fixed_string<constant::buffer::kMax32> id;
        for ( size_t number = row._listStage.size() + 1;; ++number )
        {
            formatstring( id, "stage%#", number );
            if ( Internal::findStageIndex( row, id.c_str() ).has_value() == false )
                break;
        }
        // 다음 단계도 끝 표시도 없는 단계는 로더가 경고한다 — 완료 단계로 두고 이은 뒤 고친다
        const bool bAdded = addElement( row._element, Internal::kStageElement,
                                        {
                                            CatalogXMLNewAttribute{       XMLFields::getFieldAttributeName( &QuestStep::_id ),          id.c_str()},
                                            CatalogXMLNewAttribute{XMLFields::getFieldAttributeName( &QuestStep::_bComplete ), Internal::kTrueText}
        } );
        return bAdded ? Internal::findStageIndex( _listQuest[quest], id.c_str() ) : nullopt;
    }

    bool QuestFlowEditModel::removeStages( uint32 quest, const vector<uint32>& listStage )
    {
        using Internal = QuestFlowEditModelInternal;
        vector<int32> listRemovedElement;
        for ( const uint32 stage : listStage )
        {
            const QuestStageRow* pStage = findStage( quest, stage );
            if ( pStage == nullptr )
                return false;
            listRemovedElement.push_back( pStage->_element );
        }
        if ( listRemovedElement.empty() )
            return false;
        const QuestRow&                 row = _listQuest[quest];
        vector<CatalogElementAttribute> listAttribute;
        const string                    stageNextName  = XMLFields::getFieldAttributeName( &QuestStep::_nextStage );
        const string                    branchNextName = XMLFields::getFieldAttributeName( &QuestBranch::_nextStage );
        for ( uint32 other = 0; other < static_cast<uint32>( row._listStage.size() ); ++other )
        {
            if ( VectorUtil::contains( listStage, other ) )
                continue;
            // 뺀 단계 다음의 남는 단계로 잇되, 그것이 자기 자신이면(둘이 서로를 가리켰다) 제자리를 도는 단계가 되므로 잇지 않는다
            const auto findJoinedID = [&row, &listStage, other]( uint32 removed ) -> optional<string>
            {
                const optional<uint32> joined = Internal::findRemainingNext( row, listStage, removed );
                if ( joined.has_value() == false || *joined == other )
                    return nullopt;
                return row._listStage[*joined]._id;
            };
            const QuestStageRow& left = row._listStage[other];
            if ( left._next.has_value() && VectorUtil::contains( listStage, *left._next ) )
                listAttribute.push_back( CatalogElementAttribute{ left._element, stageNextName, findJoinedID( *left._next ) } );
            for ( const QuestBranchRow& branch : left._listBranch )
            {
                if ( branch._next.has_value() == false || VectorUtil::contains( listStage, *branch._next ) == false )
                    continue;
                optional<string> joinedID = findJoinedID( *branch._next );
                if ( joinedID.has_value() )
                    listAttribute.push_back( CatalogElementAttribute{ branch._element, branchNextName, std::move( joinedID ) } );
                else
                    listRemovedElement.push_back( branch._element ); // 선택지는 갈 단계가 있어야 한다
            }
        }
        if ( row._retryPolicy == QuestRetryPolicy::Checkpoint && Internal::hasCheckpointExcept( row, listStage ) == false )
            listAttribute.push_back( CatalogElementAttribute{ row._element, XMLFields::getFieldAttributeName( &QuestDef::_retryPolicy ), nullopt } );
        return editElements( listAttribute, std::move( listRemovedElement ) );
    }

    bool QuestFlowEditModel::setNext( uint32 quest, uint32 stage, uint32 next )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        const QuestStageRow* pNext  = findStage( quest, next );
        if ( pStage == nullptr || pNext == nullptr )
            return false;
        return setText( pStage->_element, XMLFields::getFieldAttributeName( &QuestStep::_nextStage ), pNext->_id );
    }

    bool QuestFlowEditModel::addBranch( uint32 quest, uint32 stage, uint32 next )
    {
        using Internal              = QuestFlowEditModelInternal;
        const QuestStageRow* pStage = findStage( quest, stage );
        const QuestStageRow* pNext  = findStage( quest, next );
        if ( pStage == nullptr || pNext == nullptr )
            return false;
        fixed_string<constant::buffer::kMax32> choice;
        for ( size_t number = pStage->_listBranch.size() + 1;; ++number )
        {
            formatstring( choice, "choice%#", number );
            const bool bUsed = VectorUtil::findIndexIf( pStage->_listBranch, [&choice]( const QuestBranchRow& branch )
            { return string_view( branch._choice ) == string_view( choice.c_str() ); } )
                                   .has_value();
            if ( bUsed == false )
                break;
        }
        return addElement( pStage->_element, Internal::kBranchElement,
                           {
                               CatalogXMLNewAttribute{   XMLFields::getFieldAttributeName( &QuestBranch::_choice ), choice.c_str()},
                               CatalogXMLNewAttribute{XMLFields::getFieldAttributeName( &QuestBranch::_nextStage ),     pNext->_id}
        } );
    }

    bool QuestFlowEditModel::removeLinks( uint32 quest, const vector<QuestFlowLink>& listLink )
    {
        vector<CatalogElementAttribute> listAttribute;
        vector<int32>                   listRemovedElement;
        for ( const QuestFlowLink& link : listLink )
        {
            const QuestStageRow* pStage = findStage( quest, link._stage );
            if ( pStage == nullptr )
                return false;
            const bool bKnown = link._branch.has_value() ? *link._branch < pStage->_listBranch.size() : pStage->_next.has_value();
            if ( bKnown == false )
                return false;
            if ( link._branch.has_value() )
                listRemovedElement.push_back( pStage->_listBranch[*link._branch]._element );
            else
                listAttribute.push_back( CatalogElementAttribute{ pStage->_element, XMLFields::getFieldAttributeName( &QuestStep::_nextStage ), nullopt } );
        }
        return listLink.empty() == false && editElements( listAttribute, std::move( listRemovedElement ) );
    }

    bool QuestFlowEditModel::setBranchNext( uint32 quest, uint32 stage, uint32 branch, uint32 next )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        const QuestStageRow* pNext  = findStage( quest, next );
        if ( pStage == nullptr || pNext == nullptr )
            return false;
        return branch < pStage->_listBranch.size() && setText( pStage->_listBranch[branch]._element, XMLFields::getFieldAttributeName( &QuestBranch::_nextStage ), pNext->_id );
    }

    bool QuestFlowEditModel::setBranchChoice( uint32 quest, uint32 stage, uint32 branch, string_view choice )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        if ( pStage == nullptr || branch >= pStage->_listBranch.size() )
            return false;
        return setText( pStage->_listBranch[branch]._element, XMLFields::getFieldAttributeName( &QuestBranch::_choice ), choice );
    }

    bool QuestFlowEditModel::setStageText( uint32 quest, uint32 stage, string_view text )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        return pStage != nullptr && setText( pStage->_element, XMLFields::getFieldAttributeName( &QuestStep::_text ), text );
    }

    bool QuestFlowEditModel::setStageTimeLimit( uint32 quest, uint32 stage, float32 seconds )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        if ( pStage == nullptr )
            return false;
        const string timeName = XMLFields::getFieldAttributeName( &QuestStep::_timeLimit );
        return setText( pStage->_element, timeName, seconds == 0.0f ? string{} : makeNumber( timeName, seconds )._value );
    }

    bool QuestFlowEditModel::setStageFlag( uint32 quest, uint32 stage, string_view attribute, bool bValue )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        return pStage != nullptr && setText( pStage->_element, attribute, bValue ? string_view( QuestFlowEditModelInternal::kTrueText ) : string_view{} );
    }

    bool QuestFlowEditModel::setStageComplete( uint32 quest, uint32 stage, bool bComplete )
    {
        return setStageFlag( quest, stage, XMLFields::getFieldAttributeName( &QuestStep::_bComplete ), bComplete );
    }

    bool QuestFlowEditModel::setStageFail( uint32 quest, uint32 stage, bool bFail )
    {
        return setStageFlag( quest, stage, XMLFields::getFieldAttributeName( &QuestStep::_bFail ), bFail );
    }

    bool QuestFlowEditModel::setStageCheckpoint( uint32 quest, uint32 stage, bool bCheckpoint )
    {
        using Internal              = QuestFlowEditModelInternal;
        const QuestStageRow* pStage = findStage( quest, stage );
        if ( pStage == nullptr || pStage->_bCheckpoint == bCheckpoint )
            return false;
        const QuestRow&                 row = _listQuest[quest];
        vector<CatalogElementAttribute> listAttribute;
        CatalogElementAttribute         checkpoint{ pStage->_element, XMLFields::getFieldAttributeName( &QuestStep::_bCheckpoint ), nullopt };
        CatalogElementAttribute         retry{ row._element, XMLFields::getFieldAttributeName( &QuestDef::_retryPolicy ), nullopt };
        if ( bCheckpoint )
        {
            checkpoint._value = string( Internal::kTrueText );
            retry._value      = string( EnumNameCache::getEnumName( QuestRetryPolicy::Checkpoint ) );
        }
        listAttribute.push_back( std::move( checkpoint ) );
        if ( Internal::hasCheckpointExcept( row, { stage } ) == false )
        {
            if ( row._retryPolicy == QuestRetryPolicy::Delayed )
                listAttribute.push_back( CatalogElementAttribute{ row._element, XMLFields::getFieldAttributeName( &QuestDef::_retryDelay ), nullopt } ); // 기다리는 시간은 `Delayed` 만 받는다
            listAttribute.push_back( std::move( retry ) );
        }
        return editElements( listAttribute, {} );
    }
} // namespace sw::editor
