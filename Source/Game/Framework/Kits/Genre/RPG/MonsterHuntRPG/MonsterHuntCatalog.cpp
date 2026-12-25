#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntCatalog.h"

#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool MonsterHuntAlchemyFragment::load( const XMLNode& node, ValidationContext& context )
    {
        auto [fragment, bFragmentRead] = XMLFields::readProperties<MonsterHuntAlchemyFragment>( node, context );
        if ( bFragmentRead == false )
            return false;
        *this = std::move( fragment );
        if ( _kind == MonsterHuntAlchemyKind::Oil && _hits < 1 )
        {
            // 아이템 id 는 조각을 넣지 않은 아이템 쪽 오류(ItemCatalog.ItemInvalidFieldsSkipped)가 함께 남긴다.
            context.addError( "MonsterHuntCatalog.OilNeedsHitsMore", "<%#> oil needs hits=\"...\" of 1 or more", kFragmentName );
            return false;
        }
        return true;
    }

    SW_GAME_ITEM_FRAGMENT( MonsterHuntAlchemy, MonsterHuntAlchemyFragment );

    MonsterHuntCatalog::MonsterHuntCatalog()
        : _monsterCatalog{}
        , _signCatalog{}
        , _statusCatalog{}
        , _mutagenCatalog{}
        , _contractCatalog{}
        , _skillColorCatalog{}
        , _jobCatalog{}
        , _jobTree{}
        , _listSlotGroup{}
        , _combat{}
        , _alchemy{}
    {
    }

    hashed_string MonsterHuntCatalog::getSkillColor( const hashed_string& skillID ) const
    {
        const MonsterHuntSkillColorDef* pColor = _skillColorCatalog.find( skillID );
        return pColor != nullptr ? pColor->_color : hashed_string{};
    }

    XMLElementReadResult MonsterHuntCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<MonsterHuntCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&MonsterHuntCatalog::_alchemy>( "Alchemy" ),
            Element::of<&MonsterHuntCatalog::_combat>( "Combat" ),
            Element::of<&MonsterHuntCatalog::_listSlotGroup>( "SlotGroup" ),
            Element::of<&MonsterHuntCatalog::_skillColorCatalog>( "SkillColor" ),
            Element::of<&MonsterHuntCatalog::loadMonster>( "Monster" ),
            Element::of<&MonsterHuntCatalog::_signCatalog>( "Sign" ),
            Element::of<&MonsterHuntCatalog::_statusCatalog>( "Status" ),
            Element::of<&MonsterHuntCatalog::_mutagenCatalog>( "Mutagen" ),
            Element::of<&MonsterHuntCatalog::loadContract>( "Contract" ),
            Element::of<&MonsterHuntCatalog::loadJob>( "Job" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        // 약점은 종류(`kind`)에 따라 표식 · 연금술 아이템을 가리킨다. 갈래가 값에 달려 참조 표 한 줄로 적을 수 없어 여기서 본다. 깨진 필수 참조는 로드 실패다(표와 같은 정책).
        // 오일 · 폭탄은 아이템 카탈로그(다른 파일)라 판을 열 때 `validateItems` 가 본다.
        bool bReferenced = true;
        for ( const MonsterHuntMonsterDef& monster : _monsterCatalog.getAll() )
        {
            for ( const MonsterHuntWeakness& weakness : monster._listWeakness )
            {
                if ( weakness._kind != MonsterHuntWeaknessKind::Sign || _signCatalog.find( weakness._id ) != nullptr )
                    continue;
                context.addError( "MonsterHuntCatalog.MonsterNamesUnknownWeakness", "monster '%#' names an unknown weakness '%#' - the catalog does not load", monster._id.c_str(),
                                  weakness._id.c_str() );
                bReferenced = false;
            }
        }
        for ( const JobDef& job : _jobTree._listJob )
        {
            for ( const JobRequirement& require : job._listRequire )
            {
                if ( _jobCatalog.find( require._job ) != nullptr )
                    continue;
                context.addError( "MonsterHuntCatalog.JobRequiresUnknownJob", "job '%#' requires an unknown job '%#' - the catalog does not load", job._id.c_str(), require._job.c_str() );
                bReferenced = false;
            }
        }
        return bReferenced ? result : XMLElementReadResult::makeFailed();
    }

    bool MonsterHuntCatalog::validateStatNames( vector_reference<const utf8* const> listName ) const
    {
        ValidationContext context( kXMLRootName );
        const auto        validateStat = [&]( const hashed_string& ownerID, const hashed_string& statID )
        {
            StatBlock stat;
            if ( statID.empty() == false )
                stat.setValue( statID, 0.0f );
            (void)stat.validateNames( listName, ownerID.c_str(), context ); // 틀린 이름을 모두 적고 끝에서 판정한다
        };
        for ( const MonsterHuntMutagenDef& mutagen : _mutagenCatalog.getAll() )
        {
            validateStat( mutagen._id, mutagen._statID );
        }
        for ( const MonsterHuntJobDef& job : _jobCatalog.getAll() )
        {
            validateStat( job._id, job._statID );
        }
        return context.report();
    }

    bool MonsterHuntCatalog::validateItems( const ItemCatalog& items ) const
    {
        bool bValid = true;
        for ( const MonsterHuntMonsterDef& monster : _monsterCatalog.getAll() )
        {
            for ( const MonsterHuntWeakness& weakness : monster._listWeakness )
            {
                if ( weakness._kind == MonsterHuntWeaknessKind::Sign || items.findFragment<MonsterHuntAlchemyFragment>( weakness._id ) != nullptr )
                    continue;
                SW_LOG_ERROR_ID( "MonsterHuntCatalog.MonsterNamesUnknownWeakness", "monster '%#' names weakness '%#' that is not an item with <%#> - the contract does not open", monster._id.c_str(),
                                 weakness._id.c_str(), MonsterHuntAlchemyFragment::kFragmentName );
                bValid = false;
            }
        }
        return bValid;
    }

    bool MonsterHuntCatalog::loadMonster( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<MonsterHuntMonsterDef> monsterRead = XMLFields::readProperties<MonsterHuntMonsterDef>( node, context );
        MonsterHuntMonsterDef&                    monster     = monsterRead._value; // 람다가 잡는다 — C++17 은 구조적 바인딩을 람다로 잡지 못한다
        bool                                      bValid      = monsterRead._bValid;
        if ( monster._listElement.empty() && monster._category.empty() == false )
            monster._listElement.push_back( monster._category ); // 방어 속성을 적지 않으면 분류 하나다(`_listElement` 의 정의)
        bValid = GameDataXML::readChildrenInto( node, "Weakness", monster._listWeakness, [&]( const XMLNode& child )
        {
            PropertyReadResult<MonsterHuntWeakness> read     = XMLFields::readProperties<MonsterHuntWeakness>( child, context );
            const MonsterHuntWeakness&              weakness = read._value;
            if ( read._bValid && weakness._knowledge > monster._maxKnowledge )
            {
                context.addError( "MonsterHuntCatalog.MonsterWeaknessNeedsKnowledge", "monster '%#' weakness '%#' needs knowledge %# above maxKnowledge %#", monster._id.c_str(),
                                  weakness._id.c_str(), weakness._knowledge, monster._maxKnowledge );
                read._bValid = false;
            }
            return read;
        } ) && bValid;
        return bValid && GameDataXML::addUnique( monster, context, _monsterCatalog );
    }

    bool MonsterHuntCatalog::loadContract( const XMLNode& node, ValidationContext& context )
    {
        auto [contract, bValid] = XMLFields::readProperties<MonsterHuntContractDef>( node, context );
        for ( const XMLNode stepNode : node.children( "Step" ) )
        {
            auto [step, bStepRead] = XMLFields::readProperties<MonsterHuntContractStepDef>( stepNode, context );
            bValid                 = bStepRead && bValid;
            bValid                 = GameDataXML::readChildrenInto( stepNode, "Clue", context, step._listClue ) && bValid;
            contract._listStep.push_back( step );
        }
        return bValid && GameDataXML::addUnique( contract, context, _contractCatalog );
    }

    bool MonsterHuntCatalog::loadJob( const XMLNode& node, ValidationContext& context )
    {
        auto [job, bValid] = XMLFields::readProperties<MonsterHuntJobDef>( node, context );
        bValid             = GameDataXML::readChildrenInto( node, "Require", context, job._listRequire ) && bValid;
        if ( bValid == false || GameDataXML::addUnique( job, context, _jobCatalog ) == false )
            return false;
        _jobTree._listJob.push_back( JobDef{ job._id, job._listRequire } );
        return true;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<MonsterHuntCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( MonsterHuntCatalog, MonsterHuntCatalog, SW_KIT_API, MonsterHuntCatalog::kAssetType.withLoader( AssetTypeLoader::of<MonsterHuntCatalog>( MemoryTag::Game ) ) );
} // namespace sw
