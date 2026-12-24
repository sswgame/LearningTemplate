#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct PlayerStatsInternal
        {
            static constexpr FormatDesc kStateFormat{ "STAT" };
        };
    } // namespace
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 카탈로그
    // ------------------------------------------------------------------------------
    StatCatalog::StatCatalog()
        : _statCatalog{}
        , _achievementCatalog{}
    {
    }

    XMLElementReadResult StatCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<StatCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&StatCatalog::loadStat>( "Stat" ),
            Element::of<&StatCatalog::loadAchievement>( "Achievement" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool StatCatalog::loadStat( const XMLNode& node, ValidationContext& context )
    {
        // 칸 · 종류 이름 · 상한 >= 0 은 StatDef 의 PROPERTY 가 본다. 틀린 통계는 넣지 않는다(자르지 않는다).
        auto [def, bDefRead] = XMLFields::readProperties<StatDef>( node, context );
        if ( bDefRead == false )
            return false;
        if ( def._name.empty() )
            def._name = def._id.c_str();
        return GameDataXML::addUnique( def, context, _statCatalog );
    }

    bool StatCatalog::loadAchievement( const XMLNode& node, ValidationContext& context )
    {
        // 칸 · 필수 · 문턱 >= 0 은 AchievementDef · AchievementCondition 의 PROPERTY 가 본다. 통계 · 앞 단계가 있는지는 쓰는 쪽(`AchievementTracker::validate`)이 본다 - 원소 순서에 매이지 않는다.
        auto [def, bDefRead] = XMLFields::readProperties<AchievementDef>( node, context );
        if ( bDefRead == false )
            return false;
        const utf8* const arrChild[] = { "Condition" };
        const bool        bKnown     = node.reportUnknownChildren( arrChild, context );
        if ( GameDataXML::readChildrenInto( node, "Condition", context, def._listCondition ) == false || bKnown == false )
            return false;
        if ( def._listCondition.empty() )
        {
            context.addError( "PlayerStats.AchievementNoCondition", "업적 '%#' 에 <Condition> 이 없습니다", def._id.c_str() );
            return false;
        }
        if ( def._name.empty() )
            def._name = def._id.c_str();
        return GameDataXML::addUnique( def, context, _achievementCatalog );
    }

    // ------------------------------------------------------------------------------
    // 값
    // ------------------------------------------------------------------------------
    PlayerStats::PlayerStats( const StatCatalog& catalog )
        : _catalog{ catalog }
        , _mapValue{}
        , _changedMulticast{}
    {
    }

    bool PlayerStats::increment( const hashed_string& id, int64 amount )
    {
        const StatDef* pDef = findDefForUse( id, StatKind::Counter, StatKind::Counter );
        if ( pDef == nullptr || amount <= 0 )
            return false;
        return applyValue( *pDef, getValue( id ) + static_cast<float64>( amount ) );
    }

    bool PlayerStats::submit( const hashed_string& id, float64 value )
    {
        const StatDef* pDef = findDefForUse( id, StatKind::Max, StatKind::Min );
        if ( pDef == nullptr )
            return false;
        const float64* const pCurrent = findValue( id );
        if ( pCurrent != nullptr )
        {
            const bool bBetter = pDef->_kind == StatKind::Max ? value > *pCurrent : value < *pCurrent;
            if ( bBetter == false )
                return false;
        }
        return applyValue( *pDef, value );
    }

    bool PlayerStats::addTime( const hashed_string& id, float64 seconds )
    {
        const StatDef* pDef = findDefForUse( id, StatKind::Time, StatKind::Time );
        if ( pDef == nullptr || seconds <= 0.0 )
            return false;
        return applyValue( *pDef, getValue( id ) + seconds );
    }

    float64 PlayerStats::getValue( const hashed_string& id ) const
    {
        const float64* const pValue = findValue( id );
        return pValue != nullptr ? *pValue : 0.0;
    }

    const float64* PlayerStats::findValue( const hashed_string& id ) const
    {
        const auto mapIter = _mapValue.find( id );
        return mapIter != _mapValue.end() ? &mapIter->second : nullptr;
    }

    int64 PlayerStats::toCount( float64 value )
    {
        // 0 쪽으로 버린다(2.7 초는 2). 버린 값은 정수라 반올림이 바꾸지 않고, int64 밖은 끝값이다.
        return MathUtil::roundToIntClamped<int64>( value >= 0.0 ? MathUtil::floor( value ) : MathUtil::ceil( value ) );
    }

    bool PlayerStats::hasValue( const hashed_string& id ) const
    {
        return findValue( id ) != nullptr;
    }

    void PlayerStats::reset()
    {
        _mapValue.clear();
    }

    Subscription PlayerStats::registerChangeListener( const ChangeDelegate& listener )
    {
        return _changedMulticast.add( listener );
    }

    const StatDef* PlayerStats::findDefForUse( const hashed_string& id, StatKind expectedKind, StatKind alternateKind ) const
    {
        const StatDef* pDef = _catalog.findStat( id );
        if ( pDef == nullptr )
        {
            SW_LOG_WARNING_ID( "PlayerStats.UnknownStatIgnored", "Unknown stat '%#' - ignored", id.c_str() );
            return nullptr;
        }
        if ( pDef->_kind != expectedKind && pDef->_kind != alternateKind )
        {
            SW_LOG_WARNING_ID( "PlayerStats.StatStatNotHow", "Stat '%#' is a %# stat - %# is not how it takes values", id.c_str(), getEnumName( pDef->_kind ), getEnumName( expectedKind ) );
            return nullptr;
        }
        return pDef;
    }

    bool PlayerStats::applyValue( const StatDef& def, float64 newValue )
    {
        // NaN 은 어떤 비교에도 거짓이라 `submit` · `addTime` 의 검사를 지나고, 한 번 들면 기록이 다시 바뀌지 않으며 저장한 파일은 읽기가 통째로 거절한다.
        if ( MathUtil::isFinite( newValue ) == false )
        {
            SW_LOG_ERROR_ID( "PlayerStats.NonFiniteValueRefused", "통계 '%#' 가 유한하지 않은 값을 거절했다", def._id.c_str() );
            return false;
        }
        if ( def._maxValue > 0.0 )
            newValue = MathUtil::min( newValue, def._maxValue );
        const auto    mapIter  = _mapValue.find( def._id );
        const bool    bHad     = mapIter != _mapValue.end();
        const float64 oldValue = bHad ? mapIter->second : 0.0;
        if ( bHad && oldValue == newValue )
            return false;
        if ( bHad )
            mapIter->second = newValue;
        else
            _mapValue.emplace( def._id, newValue );
        StatChange change{};
        change._id       = def._id;
        change._oldValue = oldValue;
        change._newValue = newValue;
        change._kind     = def._kind;
        // 듣는 쪽이 순회 중에 등록하거나 해제해도 된다(멀티캐스트가 해제를 방송 뒤로 미룬다).
        _changedMulticast.broadcast( change );
        return true;
    }

    void PlayerStats::serializeState( StateIO& io )
    {
        io.header( PlayerStatsInternal::kStateFormat );
        // 카탈로그 순서대로 쓴다. 같은 값이면 같은 바이트가 나온다. 카탈로그에 없는 값은 애초에 보관하지 않는다.
        uint32 statCount = 0;
        if ( io.isWriting() )
        {
            for ( const StatDef& def : _catalog.getStats() )
            {
                statCount += hasValue( def._id ) ? 1u : 0u;
            }
        }
        io.count( sizeof( uint32 ) + sizeof( float64 ), statCount );
        if ( io.isOk() == false )
            return;
        if ( io.isWriting() )
        {
            for ( const StatDef& def : _catalog.getStats() )
            {
                const float64* const pValue = findValue( def._id );
                if ( pValue == nullptr )
                    continue;
                hashed_string id    = def._id;
                float64       value = *pValue;
                io.value( id );
                io.value( value );
            }
            return;
        }
        unordered_map<hashed_string, float64> mapValue;
        for ( uint32 index = 0; index < statCount; ++index )
        {
            hashed_string id;
            float64       value = 0.0;
            io.value( id );
            io.value( value );
            if ( io.isOk() == false )
                return;
            if ( _catalog.findStat( id ) == nullptr )
            {
                SW_LOG_WARNING_ID( "PlayerStats.SavedStatNoDefinition", "Saved stat '%#' has no definition any more - dropped", id.c_str() );
                continue;
            }
            mapValue[id] = value;
        }
        _mapValue = std::move( mapValue );
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<StatCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( StatCatalog, StatCatalog, SW_GAME_API, StatCatalog::kAssetType.withLoader( AssetTypeLoader::of<StatCatalog>( MemoryTag::Game ) ) );
} // namespace sw
