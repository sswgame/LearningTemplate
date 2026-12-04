#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureLifeCatalog.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Foundation/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"

namespace sw
{
    namespace
    {
        struct CreatureLifeCatalogInternal
        {
            /** @brief 패턴 기호 하나의 뜻을 나타냅니다. */
            struct SymbolKey
            {
                hashed_string _object{};
                utf8          _symbol{ 0 };
            };

            /** @brief 오브젝트 이름을 반환합니다. `empty` 는 빈 셀(빈 id)입니다. */
            static hashed_string parseObject( string_view text )
            {
                const hashed_string object( text );
                return object == hashed_string( "empty" ) ? hashed_string{} : object;
            }

            /** @brief `<Key>` 와 `<Row>` 로 패턴을 읽습니다. 행 길이가 다르거나 모르는 기호이면 false 를 반환합니다. */
            [[nodiscard]] static bool parsePattern( const XMLNode& node, ValidationContext& context, const utf8* pHabitatID, HabitatDef& outHabitat )
            {
                vector<SymbolKey> listKey;
                for ( XMLNode keyNode = node.findChild( "Key" ); keyNode; keyNode = keyNode.findNextSibling( "Key" ) )
                {
                    const string_view symbol = keyNode.getAttributeText( "symbol" );
                    if ( symbol.size() != 1 || symbol[0] == '.' )
                    {
                        context.addError( "CreatureLifeCatalog.HabitatKeyWhoseSymbol", "habitat '%#' has a key whose symbol is not one character (or is '.')", pHabitatID );
                        return false;
                    }
                    listKey.push_back( SymbolKey{ parseObject( keyNode.getAttributeText( "object" ) ), symbol[0] } );
                }
                outHabitat._listCell.clear();
                int32 width  = 0;
                int32 height = 0;
                for ( XMLNode rowNode = node.findChild( "Row" ); rowNode; rowNode = rowNode.findNextSibling( "Row" ) )
                {
                    const string_view cells = rowNode.getAttributeText( "cells" );
                    if ( height == 0 )
                        width = static_cast<int32>( cells.size() );
                    if ( cells.empty() || static_cast<int32>( cells.size() ) != width )
                    {
                        context.addError( "CreatureLifeCatalog.HabitatRowsDifferentLength", "habitat '%#' has rows of different length", pHabitatID );
                        return false;
                    }
                    for ( const utf8 symbol : cells )
                    {
                        HabitatCell cell;
                        if ( symbol == '.' )
                        {
                            cell._bAny = SW_TRUE;
                        }
                        else
                        {
                            const SymbolKey* pKey = VectorUtil::findBy<&SymbolKey::_symbol>( listKey, symbol );
                            if ( pKey == nullptr )
                            {
                                context.addError( "CreatureLifeCatalog.HabitatUsesUnknownSymbol", "habitat '%#' uses an unknown symbol in row '%#'", pHabitatID, cells );
                                return false;
                            }
                            cell._object = pKey->_object;
                        }
                        outHabitat._listCell.push_back( cell );
                    }
                    ++height;
                }
                outHabitat._topology = GridTopology{ width, height };
                if ( height == 0 || outHabitat.countClaimedCells() == 0 )
                {
                    context.addError( "CreatureLifeCatalog.HabitatNoCellsMatch", "habitat '%#' has no cells to match", pHabitatID );
                    return false;
                }
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    int32 HabitatDef::countClaimedCells() const
    {
        int32 count = 0;
        for ( const HabitatCell& cell : _listCell )
        {
            if ( cell._bAny == SW_FALSE )
                ++count;
        }
        return count;
    }

    const CreatureTileRule* CreatureAbilityDef::findRule( const hashed_string& object ) const
    {
        return VectorUtil::findBy<&CreatureTileRule::_from>( _listRule, object );
    }

    bool CreatureSpeciesDef::isFavoriteHabitat( const hashed_string& habitatID ) const
    {
        return VectorUtil::contains( _listHabitat, habitatID );
    }

    bool CreatureSpeciesDef::isFavoriteFood( const hashed_string& itemID ) const
    {
        return VectorUtil::contains( _listFood, itemID );
    }

    bool CreatureSpeciesDef::isFavoriteGift( const hashed_string& itemID ) const
    {
        return VectorUtil::contains( _listGift, itemID );
    }

    bool CreatureSpeciesDef::hasAbility( const hashed_string& abilityID ) const
    {
        return VectorUtil::contains( _listAbility, abilityID );
    }

    bool CreatureSpeciesDef::canOfferRequest( const hashed_string& questID ) const
    {
        return VectorUtil::contains( _listRequest, questID );
    }

    bool CreatureSpeciesDef::canAppearIn( DayPhase phase, const hashed_string& weatherID ) const
    {
        ScheduleConditionContext context;
        context._phase   = phase;
        context._weather = weatherID;
        return _visitCondition.matches( context );
    }

    CreatureLifeCatalog::CreatureLifeCatalog()
        : _habitatCatalog{}
        , _speciesCatalog{}
        , _abilityCatalog{}
        , _listHabitatOrder{}
        , _appeal{}
        , _rules{}
        , _rulesCount{ 0 }
    {
    }

    void CreatureLifeCatalog::addHabitat( const HabitatDef& habitat )
    {
        const int32 cellCount         = habitat._topology.getCellCount();
        const bool  bMalformedHabitat = cellCount <= 0 || static_cast<int32>( habitat._listCell.size() ) != cellCount;
        if ( bMalformedHabitat )
        {
            SW_LOG_WARNING_ID( "CreatureLifeCatalog.HabitatMalformedPatternSkipped", "habitat '%#' has a malformed pattern - skipped", habitat._id.c_str() );
            return;
        }
        if ( _habitatCatalog.add( habitat ) >= 0 )
            rebuildHabitatOrder();
    }

    void CreatureLifeCatalog::rebuildHabitatOrder()
    {
        _listHabitatOrder.clear();
        for ( int32 index = 0; index < static_cast<int32>( _habitatCatalog.getCount() ); ++index )
        {
            _listHabitatOrder.push_back( index );
        }
        VectorUtil::sort<SortStability::Stable>( _listHabitatOrder, [this]( int32 lhs, int32 rhs )
        {
            return _habitatCatalog.getAt( static_cast<size_t>( lhs ) ).countClaimedCells() > _habitatCatalog.getAt( static_cast<size_t>( rhs ) ).countClaimedCells();
        } );
    }

    uint32 CreatureLifeCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        // 종은 능력 · 서식지를 가리키므로 표의 순서대로 읽고, 가리키는 id 는 모두 읽은 뒤 확인한다.
        using Element                          = XMLCatalogElement<CreatureLifeCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&CreatureLifeCatalog::loadRules>( "Rules" ),
            Element::of<&CreatureLifeCatalog::loadHabitat>( "Habitat" ),
            Element::of<&CreatureLifeCatalog::loadAbility>( "Ability" ),
            Element::of<&CreatureLifeCatalog::loadSpecies>( "Species" ),
            Element::of<&CreatureLifeCatalog::loadAppeal>( "Appeal" ).uncounted(), // 틀리면 앞의 단계를 그대로 둔다
        };
        const XMLCatalogReadResult result = XMLCatalogReadResult::readInTableOrder( *this, root, context, kArrElement );
        rebuildHabitatOrder();
        // 규칙은 데이터에만 있다 — 한 번도 `<Rules>` 를 읽지 못한 카탈로그는 로드 실패다(마을이 C++ 기본값으로 열리지 않는다, 감사 K-4).
        if ( _rulesCount == 0 )
        {
            context.addError( "CreatureLifeCatalog.RulesMissing", "<CreatureLifeCatalog> needs one <Rules .../> line (every rule value is data)" );
            return 0;
        }
        return result._loadedCount;
    }

    bool CreatureLifeCatalog::loadHabitat( const XMLNode& node, ValidationContext& context )
    {
        auto [habitat, bValid] = XMLFields::readProperties<HabitatDef>( node, context );
        bValid                 = bValid && CreatureLifeCatalogInternal::parsePattern( node, context, habitat._id.c_str(), habitat );
        if ( bValid )
            (void)_habitatCatalog.add( habitat ); // 같은 id 는 카탈로그가 알리고 뒤의 것을 버린다
        return bValid;
    }

    bool CreatureLifeCatalog::loadAbility( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<CreatureAbilityDef> abilityRead = XMLFields::readProperties<CreatureAbilityDef>( node, context );
        CreatureAbilityDef&                    ability     = abilityRead._value; // 람다가 잡는다 — C++17 은 구조적 바인딩을 람다로 잡지 못한다
        bool                                   bValid      = abilityRead._bValid;
        const auto                             readRule    = [&]( const XMLNode& ruleNode )
        {
            PropertyReadResult<CreatureTileRule> read = XMLFields::readProperties<CreatureTileRule>( ruleNode, context );
            if ( read._bValid == false )
                return read;
            CreatureTileRule& rule = read._value;
            rule._from             = CreatureLifeCatalogInternal::parseObject( rule._from.view() );
            rule._to               = CreatureLifeCatalogInternal::parseObject( rule._to.view() );
            if ( rule._from == rule._to )
            {
                context.addError( "CreatureLifeCatalog.AbilityRuleChangesNothing", "ability '%#' has a rule that changes nothing", ability._id.c_str() );
                read._bValid = false;
            }
            return read;
        };
        bValid = GameDataXML::readChildrenInto( node, "Rule", ability._listRule, readRule ) && bValid;
        if ( ability._listRule.empty() )
        {
            context.addError( "CreatureLifeCatalog.AbilityNoRuleSkipped", "ability '%#' has no <Rule> - skipped", ability._id.c_str() );
            bValid = false;
        }
        if ( bValid )
            (void)_abilityCatalog.add( ability );
        return bValid;
    }

    bool CreatureLifeCatalog::loadSpecies( const XMLNode& node, ValidationContext& context )
    {
        auto [species, bValid] = XMLFields::readProperties<CreatureSpeciesDef>( node, context, { "weathers", "phases" } );
        bValid                 = species._visitCondition.load( node, ScheduleConditionSchema{}, context, species._id.view() ) && bValid; // 적은 `weathers` · `phases` 만 절이 된다
        if ( species._listHabitat.empty() )
        {
            context.addError( "CreatureLifeCatalog.SpeciesLikesNoHabitat", "species '%#' likes no habitat - it would never come", species._id.c_str() );
            bValid = false;
        }
        if ( bValid )
            (void)_speciesCatalog.add( species );
        return bValid;
    }

    bool CreatureLifeCatalog::loadRules( const XMLNode& node, ValidationContext& context )
    {
        auto [rules, bRulesRead] = XMLFields::readProperties<CreatureTownRules>( node, context );
        if ( bRulesRead == false )
        {
            context.addError( "CreatureLifeCatalog.RulesInvalid", "<Rules> has missing or out-of-range values" );
            return false;
        }
        _rules = rules; // 덧씌우는 파일(합치기)은 규칙 전체를 바꾼다 — 칸 일부만 두지 않는다
        ++_rulesCount;
        return true;
    }

    bool CreatureLifeCatalog::loadAppeal( const XMLNode& node, ValidationContext& context )
    {
        auto [appeal, bValid] = XMLFields::readProperties<TownAppealDef>( node, context );
        bValid                = GameDataXML::readChildrenInto( node, "Tier", context, appeal._listTier ) && bValid;
        if ( appeal._listTier.empty() )
        {
            context.addError( "CreatureLifeCatalog.AppealNoTier", "<Appeal> has no <Tier>" );
            bValid = false;
        }
        if ( bValid == false )
            return false;
        VectorUtil::sort<SortStability::Stable>( appeal._listTier, []( const TownAppealTier& lhs, const TownAppealTier& rhs )
        { return lhs._minScore < rhs._minScore; } );
        _appeal = appeal;
        return true;
    }
} // namespace sw

namespace sw
{
    /** @brief `CreatureLifeCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Creatures, CreatureLifeCatalog, SW_KIT_API, CreatureLifeCatalog::kAssetType.withLoader( AssetTypeLoader::of<CreatureLifeCatalog>( MemoryTag::Game ) ) );
} // namespace sw
