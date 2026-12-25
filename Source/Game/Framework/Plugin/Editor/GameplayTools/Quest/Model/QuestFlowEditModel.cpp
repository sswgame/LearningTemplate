#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Quest/Model/QuestFlowEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct QuestFlowEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 로더(`QuestCatalog::loadQuest`, `QuestStage` · `QuestBranch` 의 PROPERTY 이름)가 읽는 철자다.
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
                return VectorUtil::findIndexIf<uint32>( quest._listStage, [id]( const QuestStageRow& stage )
                { return string_view( stage._id ) == id; } );
            }

            static string makeObjectiveText( const QuestObjective& objective )
            {
                // 이름 · 아이템 · 태그 대상 가운데 하나만 있다(로더의 규칙). 태그는 번호라 "tag" 로만 적는다.
                const utf8*                             pTarget = objective._tag.isValid() ? "tag" : objective.getTargetName().c_str();
                fixed_string<constant::buffer::kMax128> text;
                formatstring( text, "%# %# x%#", objective._kind.c_str(), pTarget, objective._count );
                return string( text.c_str() );
            }
        };
    } // namespace

    QuestFlowEditModel::QuestFlowEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogDomainEditModel{ stack, QuestCatalog::kAssetType, std::move( readInteraction ) }
        , _catalog{}
        , _listQuest{}
    {
    }

    bool QuestFlowEditModel::loadRuntime( string_view text )
    {
        return _catalog.loadFromDetachedText( text, getSession().getKindLabel() );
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
        for ( const int32 questElement : listQuestElement )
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
            collectChildren( questElement, Internal::kStageElement, listStageElement );
            for ( const int32 stageElement : listStageElement )
            {
                const string_view stageID = parsed.getElement( stageElement ).getAttributeValue( Internal::kIDAttribute );
                const QuestStage* pStage  = pQuest->findStage( hashed_string( stageID ) );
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
                row._next = Internal::findStageIndex( quest, parsed.getElement( row._element ).getAttributeValue( Internal::kNextAttribute ) );
                collectChildren( row._element, Internal::kBranchElement, listBranchElement );
                for ( const int32 branchElement : listBranchElement )
                {
                    const CatalogXMLElement& element = parsed.getElement( branchElement );
                    QuestBranchRow           branch;
                    branch._choice  = string( element.getAttributeValue( Internal::kChoiceAttribute ) );
                    branch._next    = Internal::findStageIndex( quest, element.getAttributeValue( Internal::kNextAttribute ) );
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
                                            CatalogXMLNewAttribute{      Internal::kIDAttribute,          id.c_str()},
                                            CatalogXMLNewAttribute{Internal::kCompleteAttribute, Internal::kTrueText}
        } );
        return bAdded ? Internal::findStageIndex( _listQuest[quest], id.c_str() ) : nullopt;
    }

    bool QuestFlowEditModel::removeStage( uint32 quest, uint32 stage )
    {
        using Internal                = QuestFlowEditModelInternal;
        const QuestStageRow* pRemoved = findStage( quest, stage );
        if ( pRemoved == nullptr )
            return false;
        const vector<QuestStageRow>&    listStage = _listQuest[quest]._listStage;
        vector<CatalogElementAttribute> listAttribute;
        vector<int32>                   listRemovedElement{ pRemoved->_element };
        for ( uint32 other = 0; other < static_cast<uint32>( listStage.size() ); ++other )
        {
            if ( other == stage )
                continue;
            // 뺀 단계의 다음으로 잇되, 그것이 자기 자신이면(둘이 서로를 가리켰다) 제자리를 도는 단계가 되므로 잇지 않는다
            const bool       bRelink = pRemoved->_next.has_value() && *pRemoved->_next != stage && *pRemoved->_next != other;
            optional<string> joinedID;
            if ( bRelink )
                joinedID = listStage[*pRemoved->_next]._id;
            if ( listStage[other]._next == optional<uint32>{ stage } )
                listAttribute.push_back( CatalogElementAttribute{ listStage[other]._element, Internal::kNextAttribute, joinedID } );
            for ( const QuestBranchRow& branch : listStage[other]._listBranch )
            {
                if ( branch._next != optional<uint32>{ stage } )
                    continue;
                if ( bRelink )
                    listAttribute.push_back( CatalogElementAttribute{ branch._element, Internal::kNextAttribute, joinedID } );
                else
                    listRemovedElement.push_back( branch._element ); // 선택지는 갈 단계가 있어야 한다
            }
        }
        return editElements( listAttribute, std::move( listRemovedElement ) );
    }

    bool QuestFlowEditModel::setNext( uint32 quest, uint32 stage, optional<uint32> next )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        if ( pStage == nullptr )
            return false;
        if ( next.has_value() == false )
            return setText( pStage->_element, QuestFlowEditModelInternal::kNextAttribute, string_view{} );
        const QuestStageRow* pNext = findStage( quest, *next );
        return pNext != nullptr && setText( pStage->_element, QuestFlowEditModelInternal::kNextAttribute, pNext->_id );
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
                               CatalogXMLNewAttribute{Internal::kChoiceAttribute, choice.c_str()},
                               CatalogXMLNewAttribute{  Internal::kNextAttribute,     pNext->_id}
        } );
    }

    bool QuestFlowEditModel::removeBranch( uint32 quest, uint32 stage, uint32 branch )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        return pStage != nullptr && branch < pStage->_listBranch.size() && removeElement( pStage->_listBranch[branch]._element );
    }

    bool QuestFlowEditModel::setBranchNext( uint32 quest, uint32 stage, uint32 branch, uint32 next )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        const QuestStageRow* pNext  = findStage( quest, next );
        if ( pStage == nullptr || pNext == nullptr )
            return false;
        return branch < pStage->_listBranch.size() && setText( pStage->_listBranch[branch]._element, QuestFlowEditModelInternal::kNextAttribute, pNext->_id );
    }

    bool QuestFlowEditModel::setBranchChoice( uint32 quest, uint32 stage, uint32 branch, string_view choice )
    {
        const QuestStageRow* pStage = findStage( quest, stage );
        if ( pStage == nullptr || branch >= pStage->_listBranch.size() )
            return false;
        return setText( pStage->_listBranch[branch]._element, QuestFlowEditModelInternal::kChoiceAttribute, choice );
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
        const QuestRow& row        = _listQuest[quest];
        uint32          otherCount = 0; // 다른 단계의 표시 수
        for ( const QuestStageRow& other : row._listStage )
        {
            if ( other._bCheckpoint && &other != pStage )
                ++otherCount;
        }
        vector<CatalogElementAttribute> listAttribute;
        CatalogElementAttribute         checkpoint{ pStage->_element, Internal::kCheckpointAttribute, nullopt };
        CatalogElementAttribute         retry{ row._element, Internal::kRetryAttribute, nullopt };
        if ( bCheckpoint )
        {
            checkpoint._value = string( Internal::kTrueText );
            retry._value      = string( getEnumName( QuestRetryPolicy::Checkpoint ) );
        }
        listAttribute.push_back( std::move( checkpoint ) );
        if ( otherCount == 0 )
        {
            if ( row._retryPolicy == QuestRetryPolicy::Delayed )
                listAttribute.push_back( CatalogElementAttribute{ row._element, Internal::kRetryDelayAttribute, nullopt } ); // 기다리는 시간은 `Delayed` 만 받는다
            listAttribute.push_back( std::move( retry ) );
        }
        return editElements( listAttribute, {} );
    }
} // namespace sw::editor
