#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /** @brief 보상의 `<Action>` 속성 스키마입니다. */
    REFLECT()
    struct QuestRewardActionRowDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _call{};
    };

    namespace
    {
        /**
         * @brief 원소 @p node 의 자식 @p pElement(`<Reward>` · `<Failure>`)를 @p outReward 에 읽습니다. 없으면 아무것도 하지 않습니다.
         * @return `<Item>` 에 스키마(`ItemStackParams`) 오류가 있으면 false 입니다(오류는 readProperties 가 남긴다).
         */
        [[nodiscard]] bool readQuestReward( const XMLNode& node, const utf8* pElement, ValidationContext& context, QuestReward& outReward )
        {
            const XMLNode rewardNode = node.findChild( pElement );
            if ( rewardNode.isValid() == false )
                return true;
            bool bValid = outReward._values.readAttributes( rewardNode, context ); // 속성이 없으면 값 보상이 없다
            for ( const XMLNode item : rewardNode.children( "Item" ) )
            {
                auto [row, bRowRead] = XMLFields::readProperties<ItemStackParams>( item, context );
                if ( bRowRead == false )
                {
                    bValid = false;
                    continue;
                }
                outReward._items.addItem( row._item.key(), row._count );
            }
            bValid = GameDataXML::readChildrenInto( rewardNode, "Action", outReward._listAction, [&]( const XMLNode& action, GameActionCall& outCall )
            {
                auto [row, bRowRead] = XMLFields::readProperties<QuestRewardActionRowDef>( action, context );
                return bRowRead && GameActionCall::compileText( row._call, context.getSourceLabel(), outCall );
            } ) && bValid;
            return bValid;
        }

        /** @brief 스스로 세는 종류마다 태그로 세는가입니다. 쓰러뜨림만 태그로 센다(Lyra 처럼 대상을 게임플레이 태그로 맞춘다). */
        constexpr EnumArray<QuestTrackedObjectiveType, bool> kArrTagTarget = EnumArray<QuestTrackedObjectiveType, bool>::makeKeyed( {
            {  QuestTrackedObjectiveType::Defeat,  true},
            {QuestTrackedObjectiveType::Interact, false},
            {     QuestTrackedObjectiveType::Cue, false},
        } );

        /** @brief 종류 @p type 의 목표가 태그 대상이면 true 입니다. `QuestTrackedObjectiveType` 에 없는 종류(게임이 정한 것)는 이름 대상이다. */
        bool isTagTargetType( const hashed_string& type )
        {
            for ( const QuestTrackedObjectiveType counted : EnumRange<QuestTrackedObjectiveType>{} )
            {
                if ( type == QuestObjective::getCountedTypeName( counted ) )
                    return kArrTagTarget[counted];
            }
            return false;
        }
    } // namespace

    hashed_string QuestObjective::getCountedTypeName( QuestTrackedObjectiveType type )
    {
        const EnumInfo* const pInfo = EnumNameCache::findEnumInfo<QuestTrackedObjectiveType>();
        if ( pInfo == nullptr )
        {
            EnumNameCache::reportMissing( ReflectTypeName::typeFullyQualifiedName<QuestTrackedObjectiveType>() ); // 데이터가 아니라 호스트 결함이다. 빈 이름은 어떤 목표에도 세이지 않는다
            return hashed_string{};
        }
        return pInfo->getNameByValue( static_cast<int64>( type ) );
    }

    const QuestStep* QuestDef::findStage( const hashed_string& stageID ) const
    {
        return VectorUtil::findBy<&QuestStep::_id>( _listStage, stageID );
    }

    const QuestCatalog& QuestCatalog::getEmpty()
    {
        static const QuestCatalog s_empty{};
        return s_empty;
    }

    XMLElementReadResult QuestCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<QuestCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&QuestCatalog::loadQuest>( "Quest" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool QuestCatalog::loadQuest( const XMLNode& questNode, ValidationContext& context )
    {
        // 기본값 · 범위는 스키마가 정한다. 칸 하나라도 오류면 그 퀘스트를 넣지 않는다(오류는 readProperties 가 남긴다).
        auto [quest, bValid] = XMLFields::readProperties<QuestDef>( questNode, context );
        if ( quest._id.empty() )
            return false;
        const utf8* const pID = quest._id.c_str();
        if ( quest._name.empty() )
            quest._name = pID;
        for ( const XMLNode stageNode : questNode.children( "Stage" ) )
        {
            auto [stage, bStageRead] = XMLFields::readProperties<QuestStep>( stageNode, context );
            bValid                   = bStageRead && bValid;
            for ( const XMLNode node : stageNode.children( "Objective" ) )
            {
                auto [objective, bObjectiveRead] = XMLFields::readProperties<QuestObjective>( node, context );
                bValid                           = bObjectiveRead && bValid;
                // 대상은 아이템 · 이름 · 태그 하나다. 태그로 세는 종류(`isTagTargetType`)는 태그 칸이어야 한다(선언되지 않은 태그는 칸 읽기가 이미 거절했다).
                const bool bTagType      = isTagTargetType( objective._type );
                const bool bTagTarget    = objective._tag.isValid();
                const bool bNameTarget   = objective._target.empty() == false || objective._item.empty() == false;
                const bool bBothNames    = objective._target.empty() == false && objective._item.empty() == false;
                const bool bTargetBroken = bTagTarget == bNameTarget || bTagTarget != bTagType || bBothNames;
                if ( bObjectiveRead && bTargetBroken )
                {
                    context.addError( "QuestCatalog.ObjectiveTargetInvalid", "quest '%#' stage '%#': objective '%#' needs exactly one of item=\"id\", target=\"name\" or tag=\"Tag\" (Defeat counts tags, other types count names)",
                                      pID, stage._id.c_str(), objective._type.c_str() );
                    bValid = false;
                }
                stage._listObjective.push_back( objective );
            }
            for ( const XMLNode node : stageNode.children( "Branch" ) )
            {
                auto [branch, bBranchRead] = XMLFields::readProperties<QuestBranch>( node, context );
                bValid                     = bBranchRead && bValid;
                stage._listBranch.push_back( branch );
            }
            bValid = readQuestReward( stageNode, "Reward", context, stage._reward ) && bValid;
            quest._listStage.push_back( stage );
        }
        bValid = readQuestReward( questNode, "Failure", context, quest._failure ) && bValid;
        // 실패는 동작만 부른다. 아이템 · 값 보상은 실패를 되풀이해 얻는 길이 되고, 값은 단계 보상을 받는 키트가 실패 알림에서 읽지 않는다
        if ( quest._failure._items.isEmpty() == false || quest._failure._values.getValues().empty() == false )
        {
            context.addError( "QuestCatalog.FailureRewards", "quest '%#': <Failure> takes <Action> only, not items or values", pID );
            bValid = false;
        }
        const bool bDelayed = quest._retryPolicy == QuestRetryPolicy::Delayed;
        if ( bDelayed != ( quest._retryDelay > Duration::zero() ) )
        {
            context.addError( "QuestCatalog.RetryDelayMismatch", "quest '%#': retryDelay goes with retry=\"Delayed\" only, and Delayed needs one above 0", pID );
            bValid = false;
        }
        const bool bHasCheckpoint = ContainerUtil::containsIf( quest._listStage, []( const QuestStep& stage )
        { return stage._bCheckpoint; } );
        if ( bHasCheckpoint != ( quest._retryPolicy == QuestRetryPolicy::Checkpoint ) )
        {
            context.addError( "QuestCatalog.CheckpointMismatch", "quest '%#': retry=\"Checkpoint\" and a stage with checkpoint=\"true\" go together", pID );
            bValid = false;
        }
        // 다음 단계와 분기가 가리키는 단계가 있는지, 끝나지 못하는 단계가 없는지 확인한다.
        for ( size_t stageIndex = 0; stageIndex < quest._listStage.size(); ++stageIndex )
        {
            const QuestStep& stage = quest._listStage[stageIndex];
            if ( quest.findStage( stage._id ) != &stage )
            {
                context.addError( "QuestCatalog.QuestDuplicateStage", "quest '%#' has a duplicate stage '%#'", pID, stage._id.c_str() ); // 찾기는 앞의 것만 돌려주어 뒤의 것에는 닿지 못한다
                bValid = false;
            }
            for ( size_t branchIndex = 0; branchIndex < stage._listBranch.size(); ++branchIndex )
            {
                const hashed_string& choice = stage._listBranch[branchIndex]._choice;
                if ( VectorUtil::findBy<&QuestBranch::_choice>( stage._listBranch, choice ) == &stage._listBranch[branchIndex] )
                    continue;
                context.addError( "QuestCatalog.QuestDuplicateChoice", "퀘스트 '%#' 단계 '%#' 에 선택지 '%#' 가 둘 있다 - 고르기(`QuestLog::choose`)는 앞의 것만 따라가 뒤의 갈래에는 닿지 못한다", pID, stage._id.c_str(), choice.c_str() );
                bValid = false;
            }
            const bool bDeadEnd = stage._bComplete == false && stage._bFail == false && stage._nextStage.empty() && stage._listBranch.empty();
            if ( bDeadEnd )
                context.addWarning( "QuestCatalog.QuestStageDeadEnd", "quest '%#' stage '%#' has no next stage and is neither complete nor fail - the quest stays active forever", pID, stage._id.c_str() );
            // 보상은 완료 단계에서만 준다. 앞 단계의 보상은 퀘스트를 포기 · 실패한 뒤 다시 받으면 다시 나간다(받은 단계 기록이 없다, 감사 G-4 보상 복제 길).
            if ( stage._reward.isEmpty() == false && stage._bComplete == false )
            {
                context.addError( "QuestCatalog.StageRewardBeforeComplete", "quest '%#' stage '%#' gives a reward but is not the complete stage - abandoning and taking the quest again would repeat it; move the reward to the complete stage", pID, stage._id.c_str() );
                bValid = false;
            }
            // 없는 단계로 가는 다음 · 갈래는 참조 표(`engine/settings/data_catalog_references.xml` — 같은 퀘스트 안)가 오류로 알리고 로드를 멈춘다(예전에는 경고만 하고 영원히 도는 퀘스트가 섰다).
        }
        if ( quest._listStage.empty() )
        {
            context.addWarning( "QuestCatalog.QuestNoStages", "quest '%#' has no stages", pID );
            return false;
        }
        if ( bValid == false )
        {
            context.addError( "QuestCatalog.QuestInvalidFieldsSkipped", "quest '%#' has invalid fields - skipped", pID );
            return false;
        }
        return GameDataXML::addUnique( quest, context, *this );
    }

    /** @brief `QuestCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Quests, QuestCatalog, SW_GAME_API, QuestCatalog::kAssetType.withLoader( AssetTypeLoader::of<QuestCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "QuestCatalog.cpp.gen.inl"
