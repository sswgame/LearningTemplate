#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/CreatureLife/CreatureLifeCatalog.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    /** @brief 서식지의 `<Key>` 한 줄입니다(패턴 기호의 뜻). */
    REFLECT()
    struct HabitatKeyParams
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        string _symbol{}; ///< 한 글자(`.` 제외)
        PROPERTY( Name = "object" )
        string _id{}; ///< 마을 오브젝트의 이름 — `CatalogKey<HabitatKeyParams>` 가 가리킨다. `empty` 나 빈 값은 빈 셀이다
    };

    /** @brief 서식지의 `<Row>` 한 줄입니다. */
    REFLECT()
    struct HabitatRowParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _cells{};
    };

    /** @brief `<Habitat>` 의 패턴 자식입니다. 머리 속성(`HabitatDef`)과 같은 원소를 읽고, `HabitatDef::_listCell` · `_topology` 로 옮깁니다. */
    REFLECT()
    struct HabitatPatternParams
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Key" )
        vector<HabitatKeyParams> _listKey{};
        PROPERTY( XMLForm = Repeated, Name = "Row" )
        vector<HabitatRowParams> _listRow{};
    };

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

            /** @brief `<Key>` 와 `<Row>` 줄로 패턴을 만듭니다. 행 길이가 다르거나 모르는 기호이면 false 를 반환합니다. */
            [[nodiscard]] static bool parsePattern( const HabitatPatternParams& pattern, ValidationContext& context, const utf8* pHabitatID, HabitatDef& outHabitat )
            {
                vector<SymbolKey> listKey;
                for ( const HabitatKeyParams& key : pattern._listKey )
                {
                    if ( key._symbol.size() != 1 || key._symbol[0] == '.' )
                    {
                        context.addError( "CreatureLifeCatalog.HabitatKeyWhoseSymbol", "habitat '%#' has a key whose symbol is not one character (or is '.')", pHabitatID );
                        return false;
                    }
                    listKey.push_back( SymbolKey{ parseObject( key._id ), key._symbol[0] } );
                }
                outHabitat._listCell.clear();
                int32 width  = 0;
                int32 height = 0;
                for ( const HabitatRowParams& row : pattern._listRow )
                {
                    const string_view cells = row._cells;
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

    int32 HabitatDef::countClaimedCells() const
    {
        return ContainerUtil::countIf( _listCell, []( const HabitatCell& cell )
        { return cell._bAny == SW_FALSE; } );
    }

    const CreatureTileRule* CreatureAbilityDef::findRule( const hashed_string& object ) const
    {
        return VectorUtil::findBy<&CreatureTileRule::_from>( _listRule, object );
    }

    bool CreatureSpeciesDef::isFavoriteHabitat( const hashed_string& habitatID ) const
    {
        return VectorUtil::contains( _listHabitat, habitatID );
    }

    bool CreatureSpeciesDef::canOfferRequest( const hashed_string& questID ) const
    {
        return VectorUtil::contains( _listRequest, questID );
    }

    bool CreatureSpeciesDef::canAppearIn( DayPhase phase, const hashed_string& weatherID ) const
    {
        const bool bPhaseMatched   = _listPhase.empty() || VectorUtil::contains( _listPhase, phase );
        const bool bWeatherMatched = _listWeather.empty() || VectorUtil::contains( _listWeather, weatherID );
        return bPhaseMatched && bWeatherMatched;
    }

    CreatureLifeCatalog::CreatureLifeCatalog()
        : _habitatCatalog{}
        , _speciesCatalog{}
        , _abilityCatalog{}
        , _listHabitatOrder{}
        , _appeal{}
    {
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

    XMLElementReadResult CreatureLifeCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        // 종은 능력 · 서식지를 가리키므로 표의 순서대로 읽고, 가리키는 id 는 모두 읽은 뒤 확인한다.
        using Element                          = XMLCatalogElement<CreatureLifeCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&CreatureLifeCatalog::loadHabitat>( "Habitat" ),
            Element::of<&CreatureLifeCatalog::loadAbility>( "Ability" ),
            Element::of<&CreatureLifeCatalog::loadSpecies>( "Species" ),
            Element::of<&CreatureLifeCatalog::loadAppeal>( "Appeal" ).uncounted(), // 틀리면 앞의 단계를 그대로 둔다
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( *this, root, context, _elementRows.with( kArrElement ) );
        rebuildHabitatOrder();
        return result;
    }

    bool CreatureLifeCatalog::loadHabitat( const XMLNode& node, ValidationContext& context )
    {
        auto [habitat, bValid] = XMLFields::readProperties<HabitatDef>( node, context, nullptr, &XMLFields::isChildReadByCaller );
        // 속성은 위의 머리 읽기가 보았다 — 패턴 읽기는 자식만 본다(모르는 자식도 여기서 알린다).
        const auto [pattern, bPatternRead] = XMLFields::readProperties<HabitatPatternParams>( node, context, []( const utf8* )
        { return true; } );
        bValid                             = bValid && bPatternRead && CreatureLifeCatalogInternal::parsePattern( pattern, context, habitat._id.c_str(), habitat );
        return bValid && GameDataXML::addUnique( habitat, context, _habitatCatalog );
    }

    bool CreatureLifeCatalog::loadAbility( const XMLNode& node, ValidationContext& context )
    {
        auto [ability, bValid] = XMLFields::readProperties<CreatureAbilityDef>( node, context );
        if ( bValid == false )
            return false;
        for ( CreatureTileRule& rule : ability._listRule )
        {
            rule._from = CreatureLifeCatalogInternal::parseObject( rule._from.view() );
            rule._to   = CreatureLifeCatalogInternal::parseObject( rule._to.view() );
            if ( rule._from != rule._to )
                continue;
            context.addError( "CreatureLifeCatalog.AbilityRuleChangesNothing", "ability '%#' has a rule that changes nothing", ability._id.c_str() );
            bValid = false;
        }
        if ( ability._listRule.empty() )
        {
            context.addError( "CreatureLifeCatalog.AbilityNoRuleSkipped", "ability '%#' has no <Rule> - skipped", ability._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( ability, context, _abilityCatalog );
    }

    bool CreatureLifeCatalog::loadSpecies( const XMLNode& node, ValidationContext& context )
    {
        auto [species, bValid] = XMLFields::readProperties<CreatureSpeciesDef>( node, context );
        if ( species._listHabitat.empty() )
        {
            context.addError( "CreatureLifeCatalog.SpeciesLikesNoHabitat", "species '%#' likes no habitat - it would never come", species._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( species, context, _speciesCatalog );
    }

    bool CreatureLifeCatalog::loadAppeal( const XMLNode& node, ValidationContext& context )
    {
        auto [appeal, bValid] = XMLFields::readProperties<TownAppealDef>( node, context );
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

    /** @brief `CreatureLifeCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Creatures, CreatureLifeCatalog, SW_KIT_API, CreatureLifeCatalog::kAssetType.withLoader( AssetTypeLoader::of<CreatureLifeCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "CreatureLifeCatalog.cpp.gen.inl"
