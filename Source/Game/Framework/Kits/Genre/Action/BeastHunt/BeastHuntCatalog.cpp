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
        struct BeastHuntCatalogInternal
        {
            /** @brief `<Stats>` 자식이 있으면 속성을 스킬 포인트로 읽습니다. 이름이 @p skills 에 없으면 오류입니다(`<Skill>` 을 먼저 적는다). */
            static bool readPoints( const XMLNode& node, const GameCatalog<BeastHuntSkillDef>& skills, StatBlock& outPoints, ValidationContext& context )
            {
                const XMLNode stats = node.findChild( "Stats" );
                if ( stats.isValid() == false )
                    return true;
                bool bValid = outPoints.readAttributes( stats, context );
                for ( const StatValue& point : outPoints.getValues() )
                {
                    if ( skills.find( point._name ) != nullptr )
                        continue;
                    context.addError( "BeastHunt.UnknownSkill", "<%#><Stats> gives points to unknown skill '%#' (write <Skill> first)", node.getName(), point._name.c_str() );
                    bValid = false;
                }
                return bValid;
            }
        };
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
        return ContainerUtil::countIf( loadout._listArmor, [&]( const hashed_string& armorID )
        { return _catalogArmor.find( armorID )->_set == setID; } ); // 벌의 방어구는 읽을 때 있는 것만 받는다(`loadLoadout`)
    }

    bool BeastHuntCatalog::loadWeapon( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntWeaponDef>( node, context );
        bValid             = GameDataXML::readChildrenInto( node, "Move", context, def._listMove ) && bValid;
        bValid             = GameDataXML::readChildrenInto( node, "Sharpness", context, def._listSharpness ) && bValid;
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
        bValid             = BeastHuntCatalogInternal::readPoints( node, _catalogSkill, def._points, context ) && bValid;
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
        bValid             = GameDataXML::readChildrenInto( node, "Bonus", def._listBonus, [&]( const XMLNode& bonusNode )
        {
            PropertyReadResult<BeastHuntSetBonusDef> read = XMLFields::readProperties<BeastHuntSetBonusDef>( bonusNode, context );
            read._bValid                                  = BeastHuntCatalogInternal::readPoints( bonusNode, _catalogSkill, read._value._points, context ) && read._bValid;
            return read;
        } ) && bValid;
        return bValid && GameDataXML::addUnique( def, context, _catalogSet );
    }

    bool BeastHuntCatalog::loadLoadout( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntLoadoutDef>( node, context );
        for ( const XMLNode armorNode : node.children( "Piece" ) )
        {
            auto [piece, bPiece]        = XMLFields::readProperties<BeastHuntPieceParams>( armorNode, context );
            bValid                      = bPiece && bValid;
            const hashed_string armorID = piece._armor;
            if ( _catalogArmor.find( armorID ) == nullptr )
            {
                context.addError( "BeastHunt.UnknownArmor", "<Loadout id=\"%#\"> wears unknown armor '%#' (write <Armor> first)", def._id.c_str(), armorID.c_str() );
                bValid = false;
            }
            def._listArmor.push_back( armorID );
        }
        return bValid && GameDataXML::addUnique( def, context, _catalogLoadout );
    }

    bool BeastHuntCatalog::loadMeal( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<BeastHuntMealDef>( node, context );
        bValid             = BeastHuntCatalogInternal::readPoints( node, _catalogSkill, def._points, context ) && bValid;
        bValid             = def._cost.readLines( node, "Cost", context ) && bValid;
        bool bGivesHealth  = false;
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
        bValid             = GameDataXML::readChildrenInto( node, "Piece", context, def._listPiece ) && bValid;
        bValid             = GameDataXML::readChildrenInto( node, "Place", context, def._listPlacement ) && bValid;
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
        auto [def, bValid]       = XMLFields::readProperties<BeastHuntMonsterDef>( node, context );
        const XMLNode healthNode = node.findChild( "Health" );
        const XMLNode strikeNode = node.findChild( "Strike" );
        if ( healthNode && strikeNode )
        {
            bValid = XMLFields::overlayProperties( healthNode, def._health, context ) && bValid;
            bValid = def._strike.load( strikeNode, context ) && bValid;
        }
        else
        {
            context.addError( "BeastHunt.MonsterWithoutBody", "<Monster id=\"%#\"> needs <Health> and <Strike>", def._id.c_str() );
            bValid = false;
        }
        const XMLNode rageNode = node.findChild( "Rage" );
        if ( rageNode )
            bValid = XMLFields::overlayProperties( rageNode, def._rage, context ) && bValid;
        const XMLNode rivalNode = node.findChild( "Rival" );
        if ( rivalNode )
            bValid = XMLFields::overlayProperties( rivalNode, def._rival, context ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "Attack", context, def._listAttack ) && bValid;
        if ( def._listAttack.empty() )
        {
            context.addError( "BeastHunt.MonsterWithoutAttack", "<Monster id=\"%#\"> needs at least one <Attack>", def._id.c_str() );
            bValid = false;
        }
        const XMLNode heavyNode = node.findChild( "Heavy" );
        if ( heavyNode )
        {
            bValid         = XMLFields::overlayProperties( heavyNode, def._heavy, context ) && bValid;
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
        bValid = GameDataXML::readChildrenInto( node, "Weakness", context, def._listWeakness ) && bValid;
        for ( const BeastHuntWeaknessDef& weakness : def._listWeakness )
        {
            if ( _catalogElement.find( weakness._element ) == nullptr )
            {
                context.addError( "BeastHunt.UnknownElement", "<Monster id=\"%#\"> is weak to unknown element '%#' (write <Element> first)", def._id.c_str(), weakness._element.c_str() );
                bValid = false;
            }
        }
        bValid = GameDataXML::readChildrenInto( node, "Waypoint", context, def._listWaypoint ) && bValid;
        if ( def._listWaypoint.empty() == false && def._sightRange <= 0.0f )
        {
            context.addError( "BeastHunt.PatrolWithoutSight", "<Monster id=\"%#\"> patrols but has no sightRange", def._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( def, context, _catalogMonster );
    }

    SW_MODULE_SHARED_ASSET_CACHE( BeastHuntCatalog, BeastHuntCatalog, SW_KIT_API, BeastHuntCatalog::kAssetType.withLoader( AssetTypeLoader::of<BeastHuntCatalog>( MemoryTag::Game ) ) );
} // namespace sw
