#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct ReputationCatalogInternal
        {
            static constexpr int32 kUnknownMin = 0;
            static constexpr int32 kUnknownMax = 1000;

            static void logActivityMissing( const hashed_string& factionID, const hashed_string& activityID )
            {
                SW_LOG_ERROR_ID( "Reputation.ActivityMissing", "[Reputation] 호감도 데이터의 세력 '%#' 에 활동 '%#' 이 없습니다", factionID.c_str(), activityID.c_str() );
            }
        };
    } // namespace

    XMLElementReadResult ReputationCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<ReputationCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&ReputationCatalog::loadFaction>( "Faction" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool ReputationCatalog::loadFaction( const XMLNode& node, ValidationContext& context )
    {
        // 적지 않은 칸은 FactionDef 의 초기값이다. 깨진 값 · 범위 밖 값(최대 >= 최소, 시작은 그 사이)은 그 세력을 넣지 않는 오류다(자르지 않는다).
        PropertyReadResult<FactionDef> factionRead = XMLFields::readProperties<FactionDef>( node, context );
        FactionDef&                    faction     = factionRead._value; // 람다가 잡는다 — C++17 은 구조적 바인딩을 람다로 잡지 못한다
        bool                           bValid      = factionRead._bValid;
        if ( faction._id.empty() )
            return false;
        const utf8* const pID = faction._id.c_str();
        if ( faction._name.empty() )
            faction._name = pID;
        bValid = GameDataXML::readChildrenInto( node, "Tier", faction._listTier, [&]( const XMLNode& child, ReputationTier& outTier )
        {
            // 단계의 하한을 적지 않으면 세력의 하한이다(이 데이터의 값). readProperties 는 적지 않은 하한을 0 으로 되돌리므로 덮어쓰기로 읽는다.
            outTier._minValue          = faction._minValue;
            const bool bTierRead       = XMLFields::overlayProperties( child, outTier, context ); // 이름 필수
            const bool bInFactionRange = faction._minValue <= outTier._minValue && outTier._minValue <= faction._maxValue;
            if ( bTierRead && bInFactionRange )
                return true;
            context.addError( "Reputation.FactionTierInvalid", "faction '%#' has a <Tier> without a name or with min outside [min, max]", pID );
            return false;
        } ) && bValid;
        VectorUtil::sort<SortStability::Stable>( faction._listTier, Ascending<&ReputationTier::_minValue>{} );
        bValid          = GameDataXML::readChildrenInto( node, "Link", context, faction._listLink ) && bValid; // 연결은 상대 세력과 비율을 반드시 적는다 — 빠진 비율을 0 으로 두지 않는다
        bValid          = GameDataXML::readChildrenInto( node, "Activity", context, faction._listActivity ) && bValid;
        bValid          = GameDataXML::readChildrenInto( node, "Taste", context, faction._listTaste ) && bValid;
        bool bDuplicate = VectorUtil::findDuplicateBy<&BondActivityDef::_id>( faction._listActivity ) != nullptr;
        for ( size_t index = 0; index < faction._listTaste.size(); ++index )
        {
            const BondTasteDef& taste = faction._listTaste[index];
            // 품질은 태그로 고를 때만 본다 — 아이템 하나를 적은 줄의 품질 하한은 쓰이지 않는 값이다
            const bool bByItem       = taste._itemID.empty() == false;
            const bool bOneCondition = bByItem != taste._tag.isValid();
            const bool bUnusedLimit  = bByItem && taste._minQuality > 0;
            if ( bOneCondition == false || bUnusedLimit )
            {
                context.addError( "Reputation.TasteConditionInvalid", "세력 '%#' 의 <Taste> 는 item 과 tag 중 하나만 적고, minQuality 는 tag 와만 적습니다", pID );
                bValid = false;
            }
            for ( size_t other = 0; other < index; ++other )
            {
                bDuplicate = bDuplicate || taste.isSameCondition( faction._listTaste[other] );
            }
        }
        if ( bDuplicate )
        {
            context.addError( "Reputation.FactionDuplicateRow", "faction '%#' has duplicate <Activity> or <Taste>", pID );
            bValid = false;
        }
        if ( bValid == false )
        {
            context.addError( "Reputation.FactionInvalidFieldsSkipped", "faction '%#' has invalid fields - skipped", pID );
            return false;
        }
        return GameDataXML::addUnique( faction, context, *this );
    }

    const ReputationCatalog& ReputationCatalog::getEmpty()
    {
        static const ReputationCatalog s_empty{};
        return s_empty;
    }

    ReputationState::ReputationState( const ReputationCatalog& catalog )
        : _eventBuffer{}
        , _pCatalog{ &catalog }
    {
    }

    ReputationState::Entry& ReputationState::getOrCreateEntry( const hashed_string& factionID )
    {
        Entry* pEntry = VectorUtil::findBy<&Entry::_factionID>( _listEntry, factionID );
        if ( pEntry != nullptr )
            return *pEntry;
        const FactionDef* pFaction = findFaction( factionID );
        _listEntry.push_back( Entry{} );
        _listEntry.back()._factionID   = factionID;
        _listEntry.back()._bond._value = pFaction != nullptr ? pFaction->_startValue : 0;
        return _listEntry.back();
    }

    const FactionDef* ReputationState::findFaction( const hashed_string& factionID ) const
    {
        return _pCatalog->find( factionID );
    }

    hashed_string ReputationState::getTierNameAt( const FactionDef* pFaction, const optional<int32>& tierIndex )
    {
        return tierIndex.has_value() ? pFaction->_listTier[static_cast<size_t>( *tierIndex )]._name : hashed_string{};
    }

    optional<int32> ReputationState::computeTierIndex( const FactionDef* pFaction, int32 value )
    {
        return pFaction != nullptr ? pFaction->computeTierIndex( value ) : optional<int32>{};
    }

    int64 ReputationState::applyDelta( const hashed_string& factionID, int64 delta )
    {
        const FactionDef*     pFaction = findFaction( factionID );
        Entry&                entry    = getOrCreateEntry( factionID );
        const int32           minValue = pFaction != nullptr ? pFaction->_minValue : ReputationCatalogInternal::kUnknownMin;
        const int32           maxValue = pFaction != nullptr ? pFaction->_maxValue : ReputationCatalogInternal::kUnknownMax;
        const optional<int32> oldTier  = computeTierIndex( pFaction, entry._bond._value );
        // 64 비트로 더한다(`BondValue::add`) — 미니게임 보상은 int32 끝값까지 넘기고, 읽은 값은 세력 범위 밖일 수 있다.
        const int64           changed = entry._bond.add( delta, minValue, maxValue );
        const optional<int32> newTier = computeTierIndex( pFaction, entry._bond._value );
        if ( newTier != oldTier )
        {
            ReputationEvent event;
            event._factionID = factionID;
            event._oldTier   = getTierNameAt( pFaction, oldTier );
            event._newTier   = getTierNameAt( pFaction, newTier );
            event._value     = entry._bond._value;
            _eventBuffer.push( event );
        }
        return changed;
    }

    int32 ReputationState::changeValue( const hashed_string& factionID, int32 delta )
    {
        const int64       changed  = applyDelta( factionID, delta );
        const FactionDef* pFaction = findFaction( factionID );
        if ( pFaction != nullptr && changed != 0 )
        {
            for ( const ReputationLink& link : pFaction->_listLink )
            {
                // 비율에는 상한이 없어 int32 로 바로 바꾸면 넘친다. 반올림해 int32 범위로 자른다(연결 세력의 범위가 다시 자른다).
                const float64 linked = static_cast<float64>( changed ) * static_cast<float64>( link._ratio );
                (void)applyDelta( link._factionID, MathUtil::roundToIntClamped<int32>( linked ) ); // 연결 세력의 바뀐 양은 쓰지 않는다
            }
        }
        return static_cast<int32>( MathUtil::clamp<int64>( changed, -MathUtil::kMaxInt32, MathUtil::kMaxInt32 ) );
    }

    void ReputationState::setValue( const hashed_string& factionID, int32 value )
    {
        (void)applyDelta( factionID, static_cast<int64>( value ) - getValue( factionID ) ); // 바뀐 양은 쓰지 않는다. 범위 밖이면 경계에서 멈춘다
    }

    BondResult ReputationState::canPerform( const hashed_string& factionID, const hashed_string& activityID, int32 day ) const
    {
        const FactionDef* pFaction = findFaction( factionID );
        if ( pFaction == nullptr )
            return BondResult::UnknownActivity;
        const Entry*    pEntry = VectorUtil::findBy<&Entry::_factionID>( _listEntry, factionID );
        const BondValue untouched{}; // 아직 값이 없는 세력은 아무 활동도 하지 않은 상태다
        return pFaction->canPerform( pEntry != nullptr ? pEntry->_bond : untouched, activityID, day );
    }

    BondResult ReputationState::perform( const hashed_string& factionID, const hashed_string& activityID, int32 day, const ItemDef* pGift, int32 giftQuality )
    {
        const BondResult result = canPerform( factionID, activityID, day );
        if ( result != BondResult::Ok )
            return result;
        int32 points = 0;
        (void)findFaction( factionID )->consume( getOrCreateEntry( factionID )._bond, activityID, day, pGift, giftQuality, points ); // 위에서 Ok 를 확인했다
        (void)changeValue( factionID, points );                                                                                      // 바뀐 양은 쓰지 않는다
        return BondResult::Ok;
    }

    BondResult ReputationState::performRequired( const hashed_string& factionID, const hashed_string& activityID, int32 day, const ItemDef* pGift, int32 giftQuality )
    {
        const BondResult result = perform( factionID, activityID, day, pGift, giftQuality );
        if ( result == BondResult::UnknownActivity && _pCatalog->getAll().empty() == false )
            ReputationCatalogInternal::logActivityMissing( factionID, activityID );
        return result;
    }

    optional<int32> ReputationState::findGiftSlot( const hashed_string& factionID, const hashed_string& activityID, int32 day, const Inventory& bag, const hashed_string& itemID ) const
    {
        const FactionDef* const pFaction = findFaction( factionID );
        const ItemDef* const    pGift    = bag.getCatalog().find( itemID );
        const Entry* const      pEntry   = VectorUtil::findBy<&Entry::_factionID>( _listEntry, factionID );
        return bag.findBestSlot( itemID, [&]( int32 quality )
        {
            int32 points = 0;
            if ( pFaction == nullptr )
                return points;
            BondValue preview = pEntry != nullptr ? pEntry->_bond : BondValue{}; // 기록은 사본에 남긴다 — 점수만 읽는다
            (void)pFaction->consume( preview, activityID, day, pGift, quality, points );
            return points;
        } );
    }

    bool ReputationState::hasRequiredActivities( const hashed_string& factionID, std::initializer_list<const utf8*> listActivityID ) const
    {
        for ( const utf8* pActivityID : listActivityID )
        {
            const hashed_string activityID{ pActivityID };
            if ( canPerform( factionID, activityID, 0 ) != BondResult::UnknownActivity )
                continue; // 활동이 있는지만 본다 — 횟수 상한은 상관없다
            ReputationCatalogInternal::logActivityMissing( factionID, activityID );
            return false;
        }
        return true;
    }

    void ReputationState::advanceDay()
    {
        for ( const FactionDef& faction : _pCatalog->getAll() )
        {
            if ( faction._dailyDecay <= 0 )
                continue;
            const Entry* pEntry     = VectorUtil::findBy<&Entry::_factionID>( _listEntry, faction._id );
            const bool   bUsedToday = pEntry != nullptr && pEntry->_bond._bActive;
            if ( faction._bDecayWhenIdle && bUsedToday )
                continue;
            const int64 gap = static_cast<int64>( faction._startValue ) - getValue( faction._id );
            if ( gap != 0 )
                (void)applyDelta( faction._id, MathUtil::clamp<int64>( gap, -faction._dailyDecay, faction._dailyDecay ) ); // 바뀐 양은 쓰지 않는다
        }
        for ( Entry& entry : _listEntry )
        {
            entry._bond._bActive = false;
        }
    }

    int32 ReputationState::getValue( const hashed_string& factionID ) const
    {
        const Entry* pEntry = VectorUtil::findBy<&Entry::_factionID>( _listEntry, factionID );
        if ( pEntry != nullptr )
            return pEntry->_bond._value;
        const FactionDef* pFaction = findFaction( factionID );
        return pFaction != nullptr ? pFaction->_startValue : 0;
    }

    optional<int32> ReputationState::getTierIndex( const hashed_string& factionID ) const
    {
        return computeTierIndex( findFaction( factionID ), getValue( factionID ) );
    }

    hashed_string ReputationState::getTierName( const hashed_string& factionID ) const
    {
        const FactionDef* pFaction = findFaction( factionID );
        return getTierNameAt( pFaction, computeTierIndex( pFaction, getValue( factionID ) ) );
    }

    void ReputationState::writeScheduleAffinity( ScheduleSimulation& schedule ) const
    {
        for ( int32 npcIndex = 0; npcIndex < schedule.getNPCCount(); ++npcIndex )
        {
            const optional<int32> tier = getTierIndex( schedule.getNPCID( npcIndex ) );
            if ( tier.has_value() )
                schedule.setNPCAffinity( npcIndex, *tier ); // 값이 같으면 일정이 아무 일도 하지 않는다
        }
    }

    void ReputationState::pollEvents( vector<ReputationEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void ReputationState::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 빈 id 검사는 읽기 검사(`validateRead`), 알림 비우기는 읽은 뒤 처리기가 한다
    }

    void ReputationState::validateRead( ValidationContext& context ) const
    {
        if ( VectorUtil::containsBy<&Entry::_factionID>( _listEntry, hashed_string{} ) )
            context.addError( "reputation holds a faction without an id" );
        // 찾기(`getOrCreateEntry` · `getValue`)는 앞의 것만 돌려준다 — 같은 세력이 둘이면 뒤의 값은 닿지 않는 채 저장에 남는다.
        if ( VectorUtil::findDuplicateBy<&Entry::_factionID>( _listEntry ) != nullptr )
            context.addError( "평판에 같은 세력이 둘 있다" );
    }

    // 평판을 칸으로 든 형식(`ReputationComponent`, 키트)의 상태 읽기도 같은 뒤처리를 받게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::ReputationState, ReputationState, &sw::ReputationState::discardEvents );

    /** @brief `ReputationCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Friendship, ReputationCatalog, SW_GAME_API, ReputationCatalog::kAssetType.withLoader( AssetTypeLoader::of<ReputationCatalog>( MemoryTag::Game ) ) );
} // namespace sw
