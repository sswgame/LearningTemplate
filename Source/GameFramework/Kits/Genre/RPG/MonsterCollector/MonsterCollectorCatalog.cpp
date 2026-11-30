#include "pch.h"

#include "GameFramework/Kits/Genre/RPG/MonsterCollector/MonsterCollectorCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Reflection/EnumNameCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "GameFramework/Runtime/Foundation/GameData/GameDataXML.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"
#include "GameFramework/Runtime/Foundation/Random/GameRandom.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct MonsterCollectorCatalogInternal
        {
            static constexpr const utf8* kArrStatName[kMonsterStatCount] = { "HP", "Attack", "Defense", "SpecialAttack", "SpecialDefense", "Speed" };

            /**
             * @brief "39 52 43 60 50 65" 같은 정수 여섯 개(HP 공격 방어 특공 특방 스피드 순)를 읽습니다.
             * @details 적었으면 여섯 개가 모두 @p minValue 이상의 정수여야 합니다. 모자라거나 깨진 값은 오류이고 표를 바꾸지 않습니다.
             *          @p bRequired 가 아니면 적지 않아도 되고 그때는 Def 의 초기값입니다.
             */
            [[nodiscard]] static bool readSixInts( const XMLNode& node, const utf8* pName, bool bRequired, int32 minValue, ValidationContext& context,
                                                   int32 ( &outArrValue )[kMonsterStatCount] )
            {
                const string_view text = node.getAttributeText( pName );
                if ( text.empty() )
                {
                    if ( bRequired )
                        context.addError( "MonsterCollectorCatalog.NeedsHPAttackDefense", "<%#> needs %#=\"HP Attack Defense SpecialAttack SpecialDefense Speed\"", node.getName(), pName );
                    return bRequired == false;
                }
                int32 arrValue[kMonsterStatCount] = {};
                int32 count                       = 0;
                bool  bValid                      = true;
                StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
                {
                    int32      value  = 0;
                    const bool bRoom  = count < kMonsterStatCount;
                    const bool bValue = StringUtil::parseInt( token, value ) && value >= minValue;
                    if ( bRoom == false || bValue == false )
                        bValid = false;
                    else
                        arrValue[count] = value;
                    ++count;
                } );
                if ( bValid == false || count != kMonsterStatCount )
                {
                    context.addError( "MonsterCollectorCatalog.NeedsSixIntegersMore", "<%# %#=\"%#\"> needs six integers of %# or more", node.getName(), pName, text, minValue );
                    return false;
                }
                std::copy( arrValue, arrValue + kMonsterStatCount, outArrValue );
                return true;
            }

            /**
             * @brief 지역 · 시간대에 맞는 조우표의 가중치 있는 슬롯을 차례로 @p visit 에 넘깁니다. @p visit 이 true 를 반환하면 멈춥니다.
             * @details 후보를 목록에 모으지 않으므로 조우마다 할당이 생기지 않는다. 호출자가 같은 순서로 두 번 훑는다(합을 구하고, 고른다).
             */
            template <typename TVisit>
            static void forEachCandidate( const vector<MonsterEncounterDef>& listTable, const hashed_string& area, const hashed_string& timeOfDay, TVisit&& visit )
            {
                for ( const MonsterEncounterDef& table : listTable )
                {
                    if ( table._area != area )
                        continue;
                    bool bTimeMatches = table._listTime.empty();
                    for ( const hashed_string& time : table._listTime )
                    {
                        bTimeMatches = bTimeMatches || time == timeOfDay;
                    }
                    if ( bTimeMatches == false )
                        continue;
                    for ( const MonsterEncounterSlot& slot : table._listSlot )
                    {
                        if ( slot._weight > 0 && visit( slot ) )
                            return;
                    }
                }
            }
        };
    } // namespace

    bool MonsterSpeciesDef::hasType( const hashed_string& type ) const
    {
        return VectorUtil::contains( _listType, type );
    }

    int32 MonsterNatureDef::computePercent( MonsterStat stat ) const
    {
        if ( stat == MonsterStat::HP || _raised == _lowered )
            return 100;
        if ( stat == _raised )
            return _raisedPercent;
        if ( stat == _lowered )
            return _loweredPercent;
        return 100;
    }

    MonsterCollectorCatalog::MonsterCollectorCatalog()
        : _speciesCatalog{}
        , _moveCatalog{}
        , _natureCatalog{}
        , _weatherCatalog{}
        , _encounterCatalog{}
        , _listStatusImmunity{}
        , _battleRules{}
        , _arrExpCurve{}
    {
        // 그룹마다 레벨 n 까지의 총 경험치(빠름 4n³/5 · 보통 n³ · 느림 5n³/4, 레벨 1 은 0)를 레벨 사이 차이의 표 곡선으로 둔다.
        for ( size_t group = 0; group < SW_COUNT_OF( _arrExpCurve ); ++group )
        {
            const auto computeTotal = [group]( int64 level ) -> int64
            {
                const int64 cube = level * level * level;
                return level <= 1 ? 0 : group == 0 ? cube * 4 / 5
                                  : group == 1     ? cube
                                                   : cube * 5 / 4;
            };
            vector<int64> listXPToNext;
            listXPToNext.reserve( static_cast<size_t>( kMaxLevel - 1 ) );
            for ( int64 level = 1; level < kMaxLevel; ++level )
            {
                listXPToNext.push_back( computeTotal( level + 1 ) - computeTotal( level ) );
            }
            _arrExpCurve[group].setTable( listXPToNext );
        }
    }

    void MonsterCollectorCatalog::clear()
    {
        _speciesCatalog.clear();
        _moveCatalog.clear();
        _natureCatalog.clear();
        _weatherCatalog.clear();
        _encounterCatalog.clear();
        _listStatusImmunity.clear();
        _battleRules = MonsterBattleRules{};
    }

    bool MonsterCollectorCatalog::parseStat( string_view text, MonsterStat& outStat )
    {
        for ( int32 index = 0; index < kMonsterStatCount; ++index )
        {
            if ( StringUtil::equals( text, string_view( MonsterCollectorCatalogInternal::kArrStatName[index] ), TextCase::IgnoreCase ) )
            {
                outStat = static_cast<MonsterStat>( index );
                return true;
            }
        }
        return false;
    }

    bool MonsterCollectorCatalog::rollEncounter( const hashed_string& area, const hashed_string& timeOfDay, GameRandom& random, hashed_string& outSpeciesID,
                                                 int32& outLevel ) const
    {
        using Internal    = MonsterCollectorCatalogInternal;
        int32 totalWeight = 0;
        Internal::forEachCandidate( _encounterCatalog.getAll(), area, timeOfDay, [&totalWeight]( const MonsterEncounterSlot& slot )
        {
            totalWeight += slot._weight;
            return false;
        } );
        if ( totalWeight <= 0 )
            return false;

        int32                       pick    = random.nextInt( 0, totalWeight - 1 );
        const MonsterEncounterSlot* pPicked = nullptr;
        Internal::forEachCandidate( _encounterCatalog.getAll(), area, timeOfDay, [&pick, &pPicked]( const MonsterEncounterSlot& slot )
        {
            if ( pick < slot._weight )
            {
                pPicked = &slot;
                return true;
            }
            pick -= slot._weight;
            return false;
        } );
        if ( pPicked == nullptr )
            return false;
        outSpeciesID = pPicked->_speciesID;
        outLevel     = random.nextInt( pPicked->_minLevel, pPicked->_maxLevel );
        return true;
    }

    bool MonsterCollectorCatalog::isStatusImmune( MonsterStatus status, const vector<hashed_string>& listType ) const
    {
        for ( const MonsterStatusImmunityDef& immunity : _listStatusImmunity )
        {
            if ( immunity._status != status )
                continue;
            for ( const hashed_string& immuneType : immunity._listType )
            {
                for ( const hashed_string& type : listType )
                {
                    if ( type == immuneType )
                        return true;
                }
            }
        }
        return false;
    }

    uint32 MonsterCollectorCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<MonsterCollectorCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&MonsterCollectorCatalog::_battleRules>( "Rules" ),
            Element::of<&MonsterCollectorCatalog::loadStatusImmunity>( "StatusImmunity" ),
            Element::of<&MonsterCollectorCatalog::loadMove>( "Move" ),
            Element::of<&MonsterCollectorCatalog::loadSpecies>( "Species" ),
            Element::of<&MonsterCollectorCatalog::_natureCatalog>( "Nature" ), // up 과 down 이 같으면(적지 않으면 둘 다 Attack) 보정이 없는 성격이다
            Element::of<&MonsterCollectorCatalog::_weatherCatalog>( "Weather" ),
            Element::of<&MonsterCollectorCatalog::loadEncounter>( "Encounter" ),
        };
        const XMLCatalogReadResult result = XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement );

        // 서로 가리키는 id 는 데이터 표(`engine/settings/datacatalogreferences.xml`)가 정하고 카탈로그 읽기가 이 뒤에 본다 — 쿠커도 같은 표로 본다.
        return result._loadedCount;
    }

    bool MonsterCollectorCatalog::loadStatusImmunity( const XMLNode& node, ValidationContext& context )
    {
        MonsterStatusImmunityDef immunity;
        if ( XMLFields::readProperties( node, immunity, context ) == false )
            return false;
        if ( immunity._status == MonsterStatus::None )
        {
            context.addError( "MonsterCollectorCatalog.StatusImmunityNeedsKnownStatus", "<StatusImmunity> needs a status other than None" );
            return false;
        }
        _listStatusImmunity.push_back( immunity );
        return true;
    }

    bool MonsterCollectorCatalog::loadMove( const XMLNode& node, ValidationContext& context )
    {
        MonsterMoveDef def;
        if ( XMLFields::readProperties( node, def, context ) == false )
            return false;
        // 상태이상을 거는 기술은 확률을 적는다(변화 기술도 100 을 적는다) — 분류로 기본값을 고르지 않는다.
        const bool bStatusWithoutChance = def._status != MonsterStatus::None && def._statusChance == 0;
        if ( bStatusWithoutChance )
        {
            context.addError( "MonsterCollectorCatalog.MoveSetsStatusBut", "move '%#' sets status %# but needs statusChance=\"1..100\"", def._id.c_str(), getEnumName( def._status ) );
            return false;
        }
        if ( def._statStages != 0 && def._changedStat == MonsterStat::HP )
        {
            context.addError( "MonsterCollectorCatalog.MoveCannotChangeHP", "move '%#' cannot change HP by stages", def._id.c_str() );
            return false;
        }
        return GameDataXML::addUnique( def, context, _moveCatalog );
    }

    bool MonsterCollectorCatalog::loadSpecies( const XMLNode& node, ValidationContext& context )
    {
        using Internal = MonsterCollectorCatalogInternal;
        MonsterSpeciesDef def;
        bool              bValid = XMLFields::readProperties( node, def, context, { "stats", "evYield" } );
        if ( def._listType.empty() || def._listType.size() > 2 )
        {
            context.addError( "MonsterCollectorCatalog.SpeciesTypesNeeds", "species '%#' has %# types - needs 1 or 2", def._id.c_str(), static_cast<uint32>( def._listType.size() ) );
            bValid = false;
        }
        bValid = Internal::readSixInts( node, "stats", true, 1, context, def._arrBaseStat ) && bValid;
        bValid = Internal::readSixInts( node, "evYield", false, 0, context, def._arrEvYield ) && bValid;
        for ( XMLNode child = node.findChild(); child; child = child.findNextSibling() )
        {
            if ( child.isNamed( "Learn" ) )
                bValid = GameDataXML::readInto( child, context, def._listLearn ) && bValid;
            else if ( child.isNamed( "Evolve" ) )
                bValid = GameDataXML::readInto( child, context, def._listEvolution ) && bValid;
            else
            {
                context.addError( "MonsterCollectorCatalog.SpeciesUnknownChild", "species '%#' has an unknown child <%#>", def._id.c_str(), child.getName() );
                bValid = false;
            }
        }
        if ( bValid == false )
            return false;
        // 레벨 순서가 흐트러져 있어도 "그 레벨까지 배운 마지막 네 개"가 맞게 나오도록 정렬한다. 같은 레벨은 적힌 순서를 지킨다.
        VectorUtil::stableSort( def._listLearn, []( const MonsterLearnEntry& lhs, const MonsterLearnEntry& rhs )
        { return lhs._level < rhs._level; } );
        return GameDataXML::addUnique( def, context, _speciesCatalog );
    }

    bool MonsterCollectorCatalog::loadEncounter( const XMLNode& node, ValidationContext& context )
    {
        MonsterEncounterDef def;
        bool                bValid = XMLFields::readProperties( node, def, context );
        bValid                     = GameDataXML::readChildrenInto( node, "Slot", context, def._listSlot ) && bValid;
        return bValid && GameDataXML::addUnique( def, context, _encounterCatalog );
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<MonsterCollectorCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( MonsterCollectorCatalog, MonsterCollectorCatalog, SW_KIT_API, MonsterCollectorCatalog::kAssetType.withLoader( AssetTypeLoader::of<MonsterCollectorCatalog>( MemoryTag::Game ) ) );
} // namespace sw
