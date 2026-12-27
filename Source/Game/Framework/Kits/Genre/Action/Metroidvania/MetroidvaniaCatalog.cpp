#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaAbilitySet.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    namespace
    {
        struct MetroidvaniaCatalogInternal
        {
            /** @brief 없어도 되는 원소 @p pName 을 스키마 @p TDef 의 새 값으로 읽어 돌려줍니다. 원소가 없으면 스키마 초기값이고 오류가 없습니다. */
            template <typename TDef>
            [[nodiscard]] static PropertyReadResult<TDef> readChildProperties( const XMLNode& root, const utf8* pName, ValidationContext& context )
            {
                const XMLNode node = root.findChild( pName );
                if ( node.isValid() == false )
                    return PropertyReadResult<TDef>{ TDef{}, true };
                return XMLFields::readProperties<TDef>( node, context );
            }
        };
    } // namespace

    MetroidvaniaCatalog::MetroidvaniaCatalog()
        : _abilityCatalog{}
        , _mapCatalog{}
        , _siteCatalog{}
        , _pickupCatalog{}
        , _enemyCatalog{}
        , _crestCatalog{}
        , _toolCatalog{}
        , _synergyCatalog{}
        , _questCatalog{}
        , _rushCatalog{}
        , _patternCatalog{}
        , _rules{}
        , _baseMotor{}
    {
    }

    bool MetroidvaniaCatalog::loadRules( const XMLNode& root, ValidationContext& context )
    {
        using Internal = MetroidvaniaCatalogInternal;
        // 규칙은 파일마다 통째로 정한다 — 칸의 기본값은 스키마 초기값이고 앞의 값을 이어받지 않는다.
        auto [rootDef, bValid]       = XMLFields::readProperties<MetroidvaniaCatalogRootDef>( root, context );
        auto [rules, bRulesRead]     = Internal::readChildProperties<MetroidvaniaRules>( root, "Rules", context );
        auto [health, bHealthRead]   = Internal::readChildProperties<HealthRules>( root, "Health", context );
        auto [stamina, bStaminaRead] = Internal::readChildProperties<RegenGaugeRules>( root, "Stamina", context );
        bValid                       = bRulesRead && bHealthRead && bStaminaRead && bValid;
        // 기본 몸 규칙도 데이터에만 있다 — 능력 집합이 C++ 기본값으로 몸을 열지 않는다(감사 K-4).
        PlatformerSettings baseMotor;
        const XMLNode      motorNode = root.findChild( "BaseMotor" );
        if ( motorNode.isValid() == false )
        {
            context.addError( "MetroidvaniaCatalog.BaseMotorMissing", "needs one <BaseMotor .../> line (every movement rule value is data)" );
            bValid = false;
        }
        else
        {
            auto [motor, bMotorRead] = XMLFields::readProperties<PlatformerSettings>( motorNode, context );
            baseMotor                = std::move( motor );
            bValid                   = bMotorRead && bValid;
        }
        rules._currency = rootDef._currency;

        rules._health                 = health;
        rules._health._bDownedEnabled = SW_FALSE; // 소울라이크는 기절이 없다. 체력이 0이 되면 죽는다
        rules._stamina                = stamina;
        rules._stamina._bOverheatMode = SW_FALSE;

        // 패리 창은 판정의 유일한 근거다 — 코드가 대신 정한 창을 쓰지 않는다.
        const XMLNode defense = root.findChild( "Defense" );
        if ( defense && rules._defense.load( defense, context ) == false )
            bValid = false;
        if ( rules._defense._parry.getWindows().empty() )
        {
            context.addError( "MetroidvaniaCatalog.NeedsParryLeastOne", "needs <Defense><Parry> with at least one <Window grade=\"..\" early=\"..\" late=\"..\"/>" );
            bValid = false;
        }
        if ( bValid == false )
            return false;
        _rules     = rules;
        _baseMotor = baseMotor;
        return true;
    }

    XMLElementReadResult MetroidvaniaCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        if ( loadRules( root.getRawNode(), context ) == false ) // 손 읽기: 파일마다 통째로 정하는 규칙 묶음(Rules · Health · Stamina · Defense)을 한 번에 조립한다 — 표는 그 이름을 known 으로 둔다
            return XMLElementReadResult::makeFailed();
        // 줍는 것이 능력을 가리킨다. 연결은 참조 표가 보고, 읽기는 표의 순서다.
        using Element                          = XMLCatalogElement<MetroidvaniaCatalog>;
        static constexpr Element kArrElement[] = {
            Element::known( "Rules" ),
            Element::known( "Health" ),
            Element::known( "Stamina" ),
            Element::known( "Defense" ),
            Element::known( "BaseMotor" ),
            Element::of<&MetroidvaniaCatalog::loadAbility>( "Ability" ),
            Element::of<&MetroidvaniaCatalog::_mapCatalog>( "Map" ),
            Element::of<&MetroidvaniaCatalog::_siteCatalog>( "Site" ),
            // 주는 능력은 같은 파일의 id 라 깨지면 참조 표(`engine/settings/data_catalog_references.xml`)가 로드 · 쿠킹을 실패시킨다. 부적은 아이템 카탈로그의 id 라 판을 열 때 본다.
            Element::of<&MetroidvaniaCatalog::_pickupCatalog>( "Pickup" ),
            Element::of<&MetroidvaniaCatalog::loadEnemy>( "Enemy" ),
            // 문장 → 도구, 지점 → 의뢰 · 도전, 의뢰 · 도전 → 적 연결은 판을 열 때 `validatePlacement` 가 본다.
            Element::of<&MetroidvaniaCatalog::_crestCatalog>( "Crest" ),
            Element::of<&MetroidvaniaCatalog::_toolCatalog>( "Tool" ),
            Element::of<&MetroidvaniaCatalog::_synergyCatalog>( "Synergy" ),
            Element::of<&MetroidvaniaCatalog::_questCatalog>( "Quest" ),
            Element::of<&MetroidvaniaCatalog::loadRush>( "Rush" ),
            // 적 → 패턴 연결과 패턴 안의 상태 이름은 참조 표가 본다.
            Element::of<&MetroidvaniaCatalog::loadPattern>( "Pattern" ),
        };
        return XMLCatalogLoader::readInTableOrder( *this, root, context, kArrElement );
    }

    bool MetroidvaniaCatalog::loadAbility( const XMLNode& node, ValidationContext& context )
    {
        auto [ability, bValid] = XMLFields::readProperties<MetroidvaniaAbilityDef>( node, context );
        const XMLNode motor    = node.findChild( "Motor" );
        if ( motor )
            bValid = ability._motor.readAttributes( motor, context ) && bValid;
        for ( const StatValue& value : ability._motor.getValues() )
        {
            if ( MetroidvaniaAbilitySet::isMotorSettingName( value._name ) == false )
            {
                context.addError( "MetroidvaniaCatalog.AbilityChangesUnknownMotor", "ability '%#' changes an unknown motor setting '%#'", ability._id.c_str(), value._name.c_str() );
                bValid = false;
            }
        }
        if ( bValid == false )
            return false;
        return GameDataXML::addUnique( ability, context, _abilityCatalog );
    }

    bool MetroidvaniaCatalog::loadEnemy( const XMLNode& node, ValidationContext& context )
    {
        auto [enemy, bValid] = XMLFields::readProperties<MetroidvaniaEnemyDef>( node, context );
        if ( enemy._bBoss && enemy._flag.isValid() == false )
        {
            context.addError( "MetroidvaniaCatalog.BossNeedsFlagSet", "boss '%#' needs flag=\"...\" (set when it is defeated)", enemy._id.c_str() );
            bValid = false;
        }
        const XMLNode strike = node.findChild( "Strike" );
        if ( strike && enemy._strike.load( strike, context ) == false )
            bValid = false;
        if ( bValid == false )
            return false;
        return GameDataXML::addUnique( enemy, context, _enemyCatalog );
    }

    bool MetroidvaniaCatalog::loadRush( const XMLNode& node, ValidationContext& context )
    {
        auto [rush, bValid] = XMLFields::readProperties<MetroidvaniaRushDef>( node, context );
        for ( XMLNode child = node.findChild( "Round" ); child.isValid(); child = child.findNextSibling( "Round" ) )
        {
            auto [round, bRoundRead] = XMLFields::readProperties<MetroidvaniaRushRound>( child, context );
            bValid                   = bRoundRead && bValid;
            rush._listRound.push_back( round );
        }
        if ( rush._listRound.size() < 2 )
        {
            context.addError( "MetroidvaniaCatalog.RushNeedsTwoRounds", "rush '%#' needs at least two <Round enemy=\"..\"/>", rush._id.c_str() );
            bValid = false;
        }
        if ( bValid == false )
            return false;
        return GameDataXML::addUnique( rush, context, _rushCatalog );
    }

    bool MetroidvaniaCatalog::loadPattern( const XMLNode& node, ValidationContext& context )
    {
        auto [pattern, bValid] = AIPatternDef::readXML( node, context );
        for ( const AIPatternStateDef& state : pattern._listState )
        {
            if ( state._bFire == false )
                continue;
            context.addError( "MetroidvaniaCatalog.PatternFires", "<Pattern id=\"%#\"> 의 상태 '%#' 은 fire 를 쓸 수 없습니다 - 이 키트의 적은 쏘지 않습니다", pattern._id.c_str(), state._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( pattern, context, _patternCatalog );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<MetroidvaniaCatalog>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( MetroidvaniaCatalog, MetroidvaniaCatalog, SW_KIT_API, MetroidvaniaCatalog::kAssetType.withLoader( AssetTypeLoader::of<MetroidvaniaCatalog>( MemoryTag::Game ) ) );
    SW_GAME_ITEM_FRAGMENT( MetroidvaniaCharm, MetroidvaniaCharmFragment );
} // namespace sw
