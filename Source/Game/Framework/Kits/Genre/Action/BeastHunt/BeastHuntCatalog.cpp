#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 원소 @p pElement 의 스킬 포인트(`<Stats>`) 이름이 모두 @p skills 에 있는지 봅니다. 없으면 오류입니다(`<Skill>` 을 먼저 적는다). */
        [[nodiscard]] bool validatePoints( const StatBlock& points, const utf8* pElement, const GameCatalog<BeastHuntSkillDef>& skills, ValidationContext& context )
        {
            bool bValid = true;
            for ( const StatValue& point : points.getValues() )
            {
                if ( skills.find( point._name ) != nullptr )
                    continue;
                context.addError( "BeastHunt.UnknownSkill", "<%#><Stats> gives points to unknown skill '%#' (write <Skill> first)", pElement, point._name.c_str() );
                bValid = false;
            }
            return bValid;
        }
    } // namespace

    BeastHuntCatalog::BeastHuntCatalog()
        : _rules{}
        , _board{}
        , _catalogWeapon{}
        , _catalogArmor{}
        , _catalogSkill{}
        , _catalogLoadout{}
        , _catalogMeal{}
        , _catalogElement{}
        , _catalogWater{}
        , _catalogMonster{}
        , _catalogSet{}
        , _listParty{}
        , _catalogSeason{}
        , _starterPantry{}
    {
    }

    optional<float32> BeastHuntCatalog::findHealthScale( int32 members ) const
    {
        const BeastHuntPartyDef* const pParty = VectorUtil::findBy<&BeastHuntPartyDef::_members>( _listParty, members );
        if ( pParty == nullptr )
            return nullopt;
        return pParty->_healthScale;
    }

    XMLElementReadResult BeastHuntCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rules, bRulesRead] = root.readProperties<BeastHuntRules>( context );
        if ( bRulesRead == false )
            return XMLElementReadResult::makeFailed();
        _rules = rules;

        using Element                          = XMLCatalogElement<BeastHuntCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&BeastHuntCatalog::loadWeapon>( "Weapon" ),
            Element::of<&BeastHuntCatalog::loadArmor>( "Armor" ),
            Element::of<&BeastHuntCatalog::loadSkill>( "Skill" ),
            Element::of<&BeastHuntCatalog::loadSet>( "Set" ),
            Element::of<&BeastHuntCatalog::loadLoadout>( "Loadout" ),
            Element::of<&BeastHuntCatalog::loadMeal>( "Meal" ),
            Element::of<&BeastHuntCatalog::loadParty>( "Party" ),
            Element::of<&BeastHuntCatalog::loadElement>( "Element" ),
            Element::of<&BeastHuntCatalog::loadBoard>( "Board" ),
            Element::of<&BeastHuntCatalog::loadWater>( "Water" ),
            Element::of<&BeastHuntCatalog::loadMonster>( "Monster" ),
            Element::of<&BeastHuntCatalog::loadSeason>( "Season" ),
            Element::of<&BeastHuntCatalog::loadPantry>( "Pantry" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        for ( int32 members = 1; members <= _rules._maxAllies + 1; ++members )
        {
            if ( findHealthScale( members ).has_value() == false )
            {
                context.addError( "BeastHunt.PartyTableIncomplete", "<Party members=\"%#\"> is missing", members );
                return XMLElementReadResult::makeFailed();
            }
        }
        // 세트 단계는 적힌 벌(`<Loadout>`) 가운데 하나로 채울 수 있어야 한다 — 벌은 데이터의 것뿐이다.
        bool bSetsValid = true;
        for ( const BeastHuntSetDef& set : _catalogSet.getAll() )
        {
            int32 maxPieces = 0;
            for ( const BeastHuntLoadoutDef& loadout : _catalogLoadout.getAll() )
            {
                maxPieces = MathUtil::max( maxPieces, countSetPieces( loadout, set._id ) );
            }
            CountTierUtil::forEachProblem( set._listBonus, maxPieces, [&]( const BeastHuntSetBonusDef& bonus, const utf8* pReason )
            {
                context.addError( "BeastHunt.SetBonusTier", "<Set id=\"%#\"> 의 <Bonus count=\"%#\">(벌 하나에 많아야 %# 벌): %#", set._id.c_str(), bonus._count, maxPieces, pReason );
                bSetsValid = false;
            } );
        }
        return bSetsValid ? result : XMLElementReadResult::makeFailed();
    }

    int32 BeastHuntCatalog::countSetPieces( const BeastHuntLoadoutDef& loadout, const hashed_string& setID ) const
    {
        return ContainerUtil::countIf( loadout._listArmor, [&]( const BeastHuntPieceParams& piece )
        { return _catalogArmor.find( piece._armor )->_set == setID; } ); // 벌의 방어구는 읽을 때 있는 것만 받는다(`loadLoadout`)
    }

    bool BeastHuntCatalog::loadWeapon( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntWeaponDef>( node, context );
        bool bCombo        = false;
        for ( const BeastHuntMoveDef& move : def._listMove )
        {
            bCombo = bCombo || move._type == BeastHuntMoveType::Combo;
        }
        // 근접은 예리도, 원거리는 탄창이 있어야 한다
        const bool bAmmoValid = def.isRanged() || def._listSharpness.empty() == false;
        if ( bCombo == false || bAmmoValid == false )
        {
            context.addError( "BeastHunt.WeaponIncomplete", "<Weapon id=\"%#\"> needs a ground <Move> and either <Sharpness> or a magazine", def._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( def, context, _catalogWeapon );
    }

    bool BeastHuntCatalog::loadArmor( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntArmorDef>( node, context );
        bValid             = validatePoints( def._points, node.getName(), _catalogSkill, context ) && bValid;
        return bValid && GameDataXML::addUnique( def, context, _catalogArmor );
    }

    bool BeastHuntCatalog::loadSkill( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntSkillDef>( node, context );
        return bValid && GameDataXML::addUnique( def, context, _catalogSkill );
    }

    bool BeastHuntCatalog::loadSet( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntSetDef>( node, context );
        for ( const BeastHuntSetBonusDef& bonus : def._listBonus )
        {
            bValid = validatePoints( bonus._points, "Bonus", _catalogSkill, context ) && bValid;
        }
        return bValid && GameDataXML::addUnique( def, context, _catalogSet );
    }

    bool BeastHuntCatalog::loadLoadout( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntLoadoutDef>( node, context );
        for ( const BeastHuntPieceParams& piece : def._listArmor )
        {
            if ( _catalogArmor.find( piece._armor ) != nullptr )
                continue;
            context.addError( "BeastHunt.UnknownArmor", "<Loadout id=\"%#\"> wears unknown armor '%#' (write <Armor> first)", def._id.c_str(), piece._armor.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( def, context, _catalogLoadout );
    }

    bool BeastHuntCatalog::loadMeal( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid]  = XMLFields::readProperties<BeastHuntMealDef>( node, context );
        const XMLNode stats = node.findChild( "Stats" );
        if ( stats )
            bValid = def._points.readAttributes( stats, context ) && bValid;
        bValid            = validatePoints( def._points, node.getName(), _catalogSkill, context ) && bValid;
        bValid            = def._cost.readLines( node, "Cost", context ) && bValid;
        bool bGivesHealth = false;
        for ( const BeastHuntSkillDef& skill : _catalogSkill.getAll() )
        {
            bGivesHealth = bGivesHealth || ( skill._effect == BeastHuntSkillEffect::Health && def._points.getValue( skill._id ) != 0.0f );
        }
        const bool bTimedHealth = def._duration > Duration{} && bGivesHealth;
        if ( bTimedHealth )
        {
            context.addError( "BeastHunt.TimedMealHealth", "<Meal id=\"%#\"> has a duration, so it cannot grant health", def._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( def, context, _catalogMeal );
    }

    bool BeastHuntCatalog::loadSeason( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntSeasonDef>( node, context );
        return bValid && GameDataXML::addUnique( def, context, _catalogSeason );
    }

    bool BeastHuntCatalog::loadPantry( const XMLNode& node, ValidationContext& context )
    {
        return _starterPantry.readLines( node, "Item", context );
    }

    bool BeastHuntCatalog::loadParty( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntPartyDef>( node, context );
        if ( bValid )
            _listParty.push_back( def );
        return bValid;
    }

    bool BeastHuntCatalog::loadElement( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntElementDef>( node, context );
        return bValid && GameDataXML::addUnique( def, context, _catalogElement );
    }

    bool BeastHuntCatalog::loadBoard( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntBoardDef>( node, context );
        if ( bValid == false )
            return false;
        const utf8* const pProblem = def._size > 0 ? def.findProblem() : "size is missing";
        if ( pProblem[0] != '\0' )
        {
            context.addError( "BeastHunt.BadBoard", "<Board>: %#", pProblem );
            return false;
        }
        _board = std::move( def );
        return true;
    }

    bool BeastHuntCatalog::loadWater( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntWaterDef>( node, context );
        return bValid && GameDataXML::addUnique( def, context, _catalogWater );
    }

    bool BeastHuntCatalog::loadMonster( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntMonsterDef>( node, context );
        if ( def._listAttack.empty() )
        {
            context.addError( "BeastHunt.MonsterWithoutAttack", "<Monster id=\"%#\"> needs at least one <Attack>", def._id.c_str() );
            bValid = false;
        }
        if ( def._heavy._part.empty() == false )
        {
            bool bSevering = false;
            for ( const BodyPartDef& part : def._strike._listPart )
            {
                bSevering = bSevering || ( part._name == def._heavy._part && part._severHealth > 0.0f );
            }
            if ( bSevering == false )
            {
                context.addError( "BeastHunt.HeavyWithoutPart", "<Monster id=\"%#\"> <Heavy part=\"%#\"> must name a <Part> with severHealth", def._id.c_str(), def._heavy._part.c_str() );
                bValid = false;
            }
        }
        for ( const BeastHuntWeaknessDef& weakness : def._listWeakness )
        {
            if ( _catalogElement.find( weakness._element ) == nullptr )
            {
                context.addError( "BeastHunt.UnknownElement", "<Monster id=\"%#\"> is weak to unknown element '%#' (write <Element> first)", def._id.c_str(), weakness._element.c_str() );
                bValid = false;
            }
        }
        if ( def._listWaypoint.empty() == false && def._sightRange <= 0.0f )
        {
            context.addError( "BeastHunt.PatrolWithoutSight", "<Monster id=\"%#\"> patrols but has no sightRange", def._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( def, context, _catalogMonster );
    }

    SW_MODULE_SHARED_ASSET_CACHE( BeastHuntCatalog, BeastHuntCatalog, SW_KIT_API, BeastHuntCatalog::kAssetType.withLoader( AssetTypeLoader::of<BeastHuntCatalog>( MemoryTag::Game ) ) );
} // namespace sw
