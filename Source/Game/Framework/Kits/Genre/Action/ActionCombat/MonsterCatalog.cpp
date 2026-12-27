#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/MonsterCatalog.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/expected.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool MonsterStatsDef::applyTo( AbilitySystemComponent& abilities, const hashed_string& setID ) const
    {
        const auto makeEntry = []( const hashed_string& attribute, float32 baseValue )
        {
            AbilitySetAttributeEntry entry;
            entry._attribute = attribute;
            entry._baseValue = baseValue;
            return entry;
        };
        AbilitySetAttributeSetEntry row;
        row._className = CombatAttributes::getAttributeSetClassName();
        row._listAttribute.push_back( makeEntry( CombatAttributes::maxHealth(), static_cast<float32>( _maxHP ) ) );
        row._listAttribute.push_back( makeEntry( CombatAttributes::health(), static_cast<float32>( _hp ) ) );
        row._listAttribute.push_back( makeEntry( CombatAttributes::attackPower(), static_cast<float32>( _atk ) ) );
        row._listAttribute.push_back( makeEntry( CombatAttributes::moveSpeed(), _speed ) );
        return abilities.giveAbilitySet( setID, row );
    }

    XMLElementReadResult MonsterCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 각 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 몬스터를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<MonsterCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&MonsterCatalog::_combatant>( "Combatant" ).uncounted().once(),
            Element::of<&MonsterCatalog::loadMonster>( "Monster" ),
            Element::of<&MonsterCatalog::loadPattern>( "Pattern" ).uncounted(),
        };
        // 읽었는데 하나도 없으면 실패로 본다. 성공으로 넘기면 `<Monster>` 를 `<monster>` 로 잘못 적은 오타 하나가
        // 텅 빈 카탈로그가 되고, 모든 `find` 가 nullptr 을 반환해서 그 널을 다루는 쪽이 조용히 아무것도 하지 않는다.
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        if ( validatePatternShots( context ) == false )
            return XMLElementReadResult::makeFailed();
        if ( result.isLoaded() )
            SW_LOG_INFO_ID( "MonsterCatalog.LoadedMonsterDefinitions", "Loaded %# monster definitions from %#", static_cast<int32>( result.getLoadedCount() ), context.getSourceLabel() );
        return result;
    }

    bool MonsterCatalog::loadPattern( const XMLNode& node, ValidationContext& context )
    {
        auto [pattern, bValid] = AIPatternDef::readXML( node, context );
        return bValid && GameDataXML::addUnique( pattern, context, _patternCatalog );
    }

    bool MonsterCatalog::validatePatternShots( ValidationContext& context ) const
    {
        bool bValid = true;
        for ( const MonsterDef& monster : getAll() )
        {
            // 패턴은 문서의 어디에 적어도 되므로 다 읽은 뒤에 본다.
            const AIPatternDef* const pPattern = monster._patternID.empty() ? nullptr : _patternCatalog.find( monster._patternID );
            const bool                bFires   = pPattern != nullptr && ContainerUtil::containsIf( pPattern->_listState, []( const AIPatternStateDef& state )
            { return state._bFire; } );
            if ( bFires == false || monster._listShot.empty() == false )
                continue;
            context.addError( "MonsterCatalog.PatternFiresWithoutShot", "<Monster id=\"%#\"> 의 패턴 '%#' 은 쏘는데(fire) 그 종에 <Shot> 이 없습니다", monster._id.c_str(), monster._patternID.c_str() );
            bValid = false;
        }
        return bValid;
    }

    bool MonsterCatalog::loadMonster( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<MonsterDef> read       = XMLFields::readProperties<MonsterDef>( node, context );
        MonsterDef&                    monsterDef = read._value; // 아래 람다가 잡으므로 구조적 바인딩이 아닌 참조다(바인딩 잡기는 C++20)
        bool                           bValid     = read._bValid;
        // 하위 원소의 결과에 어느 몬스터인지 단다(하위 원소에는 id 가 없다). 문맥의 출처 이름(파일)은 그대로 두고 글 머리에 `<Monster id>` 를 붙여 옮긴다.
        StringBuilder<constant::buffer::kMax512> whereBuilder;
        whereBuilder.appendFormat( "<Monster id=\"%#\">", monsterDef._id.c_str() );
        // 능력치 · AI 는 하나다. 두 번 적으면 표가 알린다(뒤의 것이 앞의 것을 말없이 덮지 않게). 사격은 줄마다 한 발이라 패턴(겨냥, 옆, 부채)을 코드 없이 적는다.
        using Element                          = XMLCatalogElement<MonsterDef>;
        static constexpr Element kArrElement[] = {
            Element::of<&MonsterDef::_stats>( "Stats" ).once(),
            Element::of<&MonsterDef::_ai>( "AI" ).once(),
            Element::of<&MonsterDef::_listShot>( "Shot" ),
        };
        bValid = GameDataXML::relayIssues( XMLSourceText{ whereBuilder.view(), {} }, node, context, [&]( ValidationContext& issues )
        {
            bool bChildValid = XMLElementReadResult::readChildren( monsterDef, node, issues, kArrElement, XMLSourceText{} ).isClean();
            // 쏘는 종의 공격 간격이 0 이면 프레임마다 쏜다(발사 빈도가 fps 에 묶인다). 패턴이 있는 종은 패턴의 fire 상태가 쏠 때를 정해 간격을 보지 않는다.
            const bool bTimedShooter = monsterDef._listShot.empty() == false && monsterDef._patternID.empty();
            if ( bTimedShooter && monsterDef._ai._attackCoolTime <= Duration::zero() )
            {
                issues.addError( "MonsterCatalog.ShooterNeedsCoolTime", "a monster with <Shot> needs <AI coolTime=\"...\"> above 0" );
                bChildValid = false;
            }
            return bChildValid;
        } ) && bValid;
        // 겹친 id 는 앞 정의를 덮지 않고 오류다(`GameDataXML::addUnique`).
        return bValid && GameDataXML::addUnique( monsterDef, context, *this );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<MonsterCatalog>::acquire`). 복사 · 이동을 막은 형식이라 다시 읽으면 떼어 낸다. 팩의 `*.monsters.xml` 은 경로 규칙, 그 밖은 접미사로 가른다. */
    SW_MODULE_SHARED_ASSET_CACHE( MonsterCatalog, MonsterCatalog, SW_KIT_API, MonsterCatalog::kAssetType.withLoader( AssetTypeLoader::of<MonsterCatalog>( MemoryTag::Game ) ) );
} // namespace sw
