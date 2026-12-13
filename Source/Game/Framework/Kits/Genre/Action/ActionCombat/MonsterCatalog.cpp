#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/MonsterCatalog.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct MonsterCatalogInternal
        {
            [[nodiscard]] static bool readPrefab( MonsterDef& def, const XMLNode& node, ValidationContext& context )
            {
                optional<string> path;
                if ( node.readAttribute( "path", Requirement::Required, path, context ) == false )
                    return false;
                def._prefabPath = *path;
                return true;
            }

            /** @brief 속성 이름이 곧 보상 이름이다. 코드가 보상 종류를 알 필요가 없다. 수량은 0 이상의 정수여야 한다. */
            [[nodiscard]] static bool readDrop( MonsterDef& def, const XMLNode& child, ValidationContext& context )
            {
                bool bValid = true;
                for ( XMLAttribute attr = child.getFirstAttribute(); attr.isValid(); attr = attr.getNext() )
                {
                    const utf8* const pRewardID = attr.getName();
                    int32             amount    = 0;
                    if ( child.readAttributeInRange( pRewardID, Requirement::Required, 0, MathUtil::kMaxInt32, amount, context ) == false )
                    {
                        bValid = false;
                        continue;
                    }
                    def._mapDrop.insert_or_assign( hashed_string( pRewardID ), amount );
                }
                return bValid;
            }
        };
    } // namespace

    bool MonsterStatsDef::applyTo( AbilitySystemComponent& abilities ) const
    {
        // 최대 체력을 먼저 쓴다 — 체력은 최대 안으로 잘린다(`CombatAttributeSet::clampCombatValue`).
        return abilities.setAttributeBaseValue( CombatAttributes::maxHealth(), static_cast<float32>( _maxHP ) ) &&
               abilities.setAttributeBaseValue( CombatAttributes::health(), static_cast<float32>( _hp ) ) &&
               abilities.setAttributeBaseValue( CombatAttributes::attackPower(), static_cast<float32>( _atk ) ) && abilities.setAttributeBaseValue( CombatAttributes::moveSpeed(), _speed );
    }

    bool MonsterCatalog::loadFromAsset( const AssetID& assetID )
    {
        const string_view assetRelativePath = assetID.view();
        if ( XMLCatalog<MonsterCatalog>::loadFromAsset( assetID ) )
            return true;
        // 파일이나 루트가 없거나 `<Monster>` 가 하나도 없는 경우다(읽는 쪽이 이미 원인을 알렸다). 코드 폴백 없이 부르기 전 카탈로그를 둔다(처음 읽기면 비어 있다).
        SW_LOG_ERROR_ID( "MonsterCatalog.GaveNoMonsterDefinitions", "%# gave no monster definitions - the monster catalog keeps its previous entries", assetRelativePath );
        return false;
    }

    XMLElementReadResult MonsterCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 각 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 몬스터를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<MonsterCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&MonsterCatalog::loadMonster>( "Monster" ),
        };
        // 읽었는데 하나도 없으면 실패로 본다. 성공으로 넘기면 `<Monster>` 를 `<monster>` 로 잘못 적은 오타 하나가
        // 텅 빈 카탈로그가 되고, 모든 `findMonster` 가 nullptr 을 반환해서 그 널을 다루는 쪽이 조용히 아무것도 하지 않는다.
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        if ( result.isLoaded() )
            SW_LOG_INFO_ID( "MonsterCatalog.LoadedMonsterDefinitions", "Loaded %# monster definitions from %#", static_cast<int32>( result.getLoadedCount() ), context.getSourceLabel() );
        return result;
    }

    bool MonsterCatalog::loadMonster( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<MonsterDef> read       = XMLFields::readProperties<MonsterDef>( node, context );
        MonsterDef&                    monsterDef = read._value; // 아래 람다가 잡으므로 구조적 바인딩이 아닌 참조다(바인딩 잡기는 C++20)
        bool                           bValid     = read._bValid;
        // 하위 원소의 결과에 어느 몬스터인지 단다(하위 원소에는 id 가 없다). 문맥의 출처 이름(파일)은 그대로 두고 글 머리에 `<Monster id>` 를 붙여 옮긴다.
        StringBuilder<constant::buffer::kMax512> whereBuilder;
        whereBuilder.appendFormat( "<Monster id=\"%#\">", monsterDef._id.c_str() );
        // 능력치 · AI · 프리팹은 하나다. 두 번 적으면 표가 알린다(뒤의 것이 앞의 것을 말없이 덮지 않게). 사격은 줄마다 한 발이라 패턴(겨냥, 옆, 부채)을 코드 없이 적는다.
        using Internal                         = MonsterCatalogInternal;
        using Element                          = XMLCatalogElement<MonsterDef>;
        static constexpr Element kArrElement[] = {
            Element::of<&MonsterDef::_stats>( "Stats" ).once(),
            Element::of<&MonsterDef::_ai>( "AI" ).once(),
            Element::of<&MonsterDef::_listShot>( "Shot" ),
            Element::of<&Internal::readPrefab>( "Prefab" ).once(),
            Element::of<&Internal::readDrop>( "Drop" ),
        };
        bValid = GameDataXML::relayIssues( XMLSourceText{ whereBuilder.view(), {} }, node, context, [&]( ValidationContext& issues )
        {
            bool bChildValid = XMLElementReadResult::readChildren( monsterDef, node, issues, kArrElement, XMLSourceText{} ).isClean();
            // 쏘는 종의 공격 간격이 0 이면 프레임마다 쏜다(발사 빈도가 fps 에 묶인다).
            if ( monsterDef._listShot.empty() == false && monsterDef._ai._attackCoolTimeSeconds <= Duration::zero() )
            {
                issues.addError( "MonsterCatalog.ShooterNeedsCoolTime", "a monster with <Shot> needs <AI coolTimeSeconds=\"...\"> above 0" );
                bChildValid = false;
            }
            return bChildValid;
        } ) && bValid;
        // 겹친 id 는 앞 정의를 덮지 않고 오류다(`GameDataXML::addUnique`).
        return bValid && GameDataXML::addUnique( monsterDef, context, *this );
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<MonsterCatalog>::acquire`). 복사 · 이동을 막은 형식이라 다시 읽으면 떼어 낸다. 팩의 `data/monsters.xml` 은 경로 규칙, 그 밖은 접미사로 가른다. */
    SW_MODULE_SHARED_ASSET_CACHE( MonsterCatalog, MonsterCatalog, SW_KIT_API, MonsterCatalog::kAssetType.withLoader( AssetTypeLoader::of<MonsterCatalog>( MemoryTag::Game ) ) );
} // namespace sw
