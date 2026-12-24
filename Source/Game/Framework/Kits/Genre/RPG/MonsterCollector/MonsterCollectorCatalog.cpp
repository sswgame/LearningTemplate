#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/MonsterCollectorCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct MonsterCollectorCatalogInternal
        {
            static constexpr int32 kFriendshipMax   = 255;
            static constexpr int32 kFriendshipStart = 70;

            /** @brief `<Friendship>` 가 적지 않은 칸의 값입니다(3 세대 이후의 범위와 잡은 개체의 시작값). */
            static BondRules makeFriendshipRules()
            {
                BondRules rules{};
                rules._minValue   = 0;
                rules._maxValue   = kFriendshipMax;
                rules._startValue = kFriendshipStart;
                return rules;
            }

            /** @brief 능력치 여섯 칸(HP 공격 방어 특공 특방 스피드 순)을 @p minValue 이상의 정수로 읽습니다. 규칙은 `XMLReadUtil::readIntArray` 입니다. */
            [[nodiscard]] static bool readStats( const XMLNode& node, const utf8* pName, Requirement requirement, int32 minValue, ValidationContext& context,
                                                 int32 ( &inoutArrValue )[kMonsterStatCount] )
            {
                return XMLReadUtil::readIntArray( node, pName, requirement, "HP Attack Defense SpecialAttack SpecialDefense Speed (integers)", context,
                                                  [minValue]( string_view token, int32& outValue )
                { return StringUtil::parseInt( token, outValue ) && outValue >= minValue; },
                                                  inoutArrValue );
            }

            /** @brief 지역 · 시간대에 맞는 조우표의 슬롯을 표 순서대로 @p outListSlot 에 모읍니다. 조우가 날 때만 부르므로 목록 할당은 걸음마다 생기지 않는다. */
            static void collectCandidates( const vector<MonsterEncounterDef>& listTable, const hashed_string& area, const hashed_string& timeOfDay,
                                           vector<const MonsterEncounterSlot*>& outListSlot )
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
                        outListSlot.push_back( &slot );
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
        , _traitCatalog{}
        , _listStatusImmunity{}
        , _battleRules{}
        , _friendshipRules{ MonsterCollectorCatalogInternal::makeFriendshipRules() }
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
        _traitCatalog.clear();
        _listStatusImmunity.clear();
        _battleRules     = MonsterBattleRules{};
        _friendshipRules = MonsterCollectorCatalogInternal::makeFriendshipRules();
    }

    bool MonsterCollectorCatalog::parseStat( string_view text, MonsterStat& outStat )
    {
        // 열거자 이름이 능력치 이름이다(이름 표를 따로 두지 않는다). `Count` 는 `tryParseEnum` 이 거절한다.
        const optional<MonsterStat> stat = tryParseEnum<MonsterStat>( text );
        if ( stat.has_value() == false )
            return false;
        outStat = *stat;
        return true;
    }

    bool MonsterCollectorCatalog::hasSharedType( const vector<hashed_string>& listType, const vector<hashed_string>& listOtherType )
    {
        return ContainerUtil::containsIf( listType, [&listOtherType]( const hashed_string& type )
        { return VectorUtil::contains( listOtherType, type ); } );
    }

    bool MonsterCollectorCatalog::rollEncounter( const hashed_string& area, const hashed_string& timeOfDay, DeterministicRandom32& random, hashed_string& outSpeciesID,
                                                 int32& outLevel ) const
    {
        vector<const MonsterEncounterSlot*> listSlot;
        MonsterCollectorCatalogInternal::collectCandidates( _encounterCatalog.getAll(), area, timeOfDay, listSlot );
        const optional<int32> index = random.pickWeightedIndex( listSlot, []( const MonsterEncounterSlot* pSlot )
        { return pSlot->_weight; } );
        if ( index.has_value() == false )
            return false;
        const MonsterEncounterSlot* pPicked = listSlot[static_cast<size_t>( *index )];
        outSpeciesID                        = pPicked->_speciesID;
        outLevel                            = random.nextInt( pPicked->_minLevel, pPicked->_maxLevel );
        return true;
    }

    bool MonsterCollectorCatalog::isStatusImmune( MonsterStatus status, const vector<hashed_string>& listType ) const
    {
        for ( const MonsterStatusImmunityDef& immunity : _listStatusImmunity )
        {
            if ( immunity._status == status && hasSharedType( listType, immunity._listType ) )
                return true;
        }
        return false;
    }

    XMLElementReadResult MonsterCollectorCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<MonsterCollectorCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&MonsterCollectorCatalog::_battleRules>( "Rules" ),
            Element::of<&MonsterCollectorCatalog::loadFriendship>( "Friendship" ),
            Element::of<&MonsterCollectorCatalog::loadStatusImmunity>( "StatusImmunity" ),
            Element::of<&MonsterCollectorCatalog::loadMove>( "Move" ),
            Element::of<&MonsterCollectorCatalog::loadSpecies>( "Species" ),
            Element::of<&MonsterCollectorCatalog::_natureCatalog>( "Nature" ), // up 과 down 이 같으면(적지 않으면 둘 다 Attack) 보정이 없는 성격이다
            Element::of<&MonsterCollectorCatalog::_weatherCatalog>( "Weather" ),
            Element::of<&MonsterCollectorCatalog::loadEncounter>( "Encounter" ),
            Element::of<&MonsterCollectorCatalog::loadTrait>( "Trait" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );

        // 서로 가리키는 id 는 데이터 표(`engine/settings/datacatalogreferences.xml`)가 정하고 카탈로그 읽기가 이 뒤에 본다 — 쿠커도 같은 표로 본다.
        return result;
    }

    bool MonsterCollectorCatalog::loadFriendship( const XMLNode& node, ValidationContext& context )
    {
        BondRules  rules           = MonsterCollectorCatalogInternal::makeFriendshipRules();
        const bool bPropertiesRead = XMLFields::overlayProperties( node, rules, context );
        if ( GameDataXML::readChildrenInto( node, "Activity", context, rules._listActivity ) == false || bPropertiesRead == false )
            return false;
        if ( rules.findActivity( hashed_string( kLevelUpActivity ) ) == nullptr )
        {
            context.addError( "MonsterCollectorCatalog.FriendshipNeedsLevelUp", "<Friendship> needs <Activity id=\"levelUp\">" );
            return false;
        }
        _friendshipRules = std::move( rules );
        return true;
    }

    bool MonsterCollectorCatalog::loadStatusImmunity( const XMLNode& node, ValidationContext& context )
    {
        auto [immunity, bImmunityRead] = XMLFields::readProperties<MonsterStatusImmunityDef>( node, context );
        if ( bImmunityRead == false )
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
        auto [def, bDefRead] = XMLFields::readProperties<MonsterMoveDef>( node, context );
        if ( bDefRead == false )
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

    bool MonsterCollectorCatalog::loadTrait( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bDefRead] = XMLFields::readProperties<MonsterTraitDef>( node, context );
        if ( bDefRead == false )
            return false;
        bool bComplete = false;
        switch ( def._effect )
        {
            case MonsterTraitEffect::PowerBoost:
            {
                bComplete = def._value > 0;
                break;
            }
            case MonsterTraitEffect::TypeImmunity:
            {
                bComplete = def._type.empty() == false;
                break;
            }
            case MonsterTraitEffect::EnterStatChange:
            {
                bComplete = def._stages != 0 && def._changedStat != MonsterStat::HP;
                break;
            }
            case MonsterTraitEffect::EndOfRoundHeal:
            {
                bComplete = def._value > 0;
                break;
            }
            case MonsterTraitEffect::LowHPHeal:
            {
                bComplete = def._value > 0 && def._bItem;
                break;
            }
        }
        if ( bComplete == false )
        {
            context.addError( "MonsterCollectorCatalog.TraitIncomplete", "trait '%#' lacks what its effect %# needs", def._id.c_str(), getEnumName( def._effect ) );
            return false;
        }
        return GameDataXML::addUnique( def, context, _traitCatalog );
    }

    bool MonsterCollectorCatalog::loadSpecies( const XMLNode& node, ValidationContext& context )
    {
        using Internal     = MonsterCollectorCatalogInternal;
        auto [def, bValid] = XMLFields::readProperties<MonsterSpeciesDef>( node, context );
        if ( def._listType.empty() || def._listType.size() > 2 )
        {
            context.addError( "MonsterCollectorCatalog.SpeciesTypesNeeds", "species '%#' has %# types - needs 1 or 2", def._id.c_str(), static_cast<uint32>( def._listType.size() ) );
            bValid = false;
        }
        bValid = Internal::readStats( node, "stats", Requirement::Required, 1, context, def._arrBaseStat ) && bValid;
        bValid = Internal::readStats( node, "evYield", Requirement::Optional, 0, context, def._arrEvYield ) && bValid;

        using Element                          = XMLCatalogElement<MonsterSpeciesDef>;
        static constexpr Element kArrElement[] = {
            Element::of<&MonsterSpeciesDef::_listLearn>( "Learn" ),
            Element::of<&MonsterSpeciesDef::_listEvolution>( "Evolve" ),
        };
        bValid = XMLElementReadResult::readChildren( def, node, context, kArrElement, XMLSourceText{} ).isClean() && bValid;
        // 이 키트에는 가방이 없어 재료를 뺄 곳이 없다.
        constexpr uint32 kSupported = EvolutionDef::kItem | EvolutionDef::kLevel | EvolutionDef::kFriendship | EvolutionDef::kTime | EvolutionDef::kPlace | EvolutionDef::kTrade;
        for ( const EvolutionDef& evolution : def._listEvolution )
        {
            const utf8* const pUnsupported = evolution.findUnsupportedCondition( kSupported );
            if ( pUnsupported == nullptr )
                continue;
            context.addError( "MonsterCollectorCatalog.EvolutionConditionUnsupported", "species '%#' cannot evolve by '%#' - monsters have no such condition", def._id.c_str(), pUnsupported );
            bValid = false;
        }
        if ( bValid == false )
            return false;
        // 레벨 순서가 흐트러져 있어도 "그 레벨까지 배운 마지막 네 개"가 맞게 나오도록 정렬한다. 같은 레벨은 적힌 순서를 지킨다.
        VectorUtil::sort<SortStability::Stable>( def._listLearn, []( const MonsterLearnEntry& lhs, const MonsterLearnEntry& rhs )
        { return lhs._level < rhs._level; } );
        return GameDataXML::addUnique( def, context, _speciesCatalog );
    }

    bool MonsterCollectorCatalog::loadEncounter( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<MonsterEncounterDef>( node, context );
        bValid             = GameDataXML::readChildrenInto( node, "Slot", context, def._listSlot ) && bValid;
        return bValid && GameDataXML::addUnique( def, context, _encounterCatalog );
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<MonsterCollectorCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( MonsterCollectorCatalog, MonsterCollectorCatalog, SW_KIT_API, MonsterCollectorCatalog::kAssetType.withLoader( AssetTypeLoader::of<MonsterCollectorCatalog>( MemoryTag::Game ) ) );
} // namespace sw
