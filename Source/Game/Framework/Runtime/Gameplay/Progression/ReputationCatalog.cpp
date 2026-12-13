#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/ReputationCatalog.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct ReputationInternal
        {
            static constexpr int32 kUnknownMin = 0;
            static constexpr int32 kUnknownMax = 1000;
        };
    } // namespace
} // namespace sw

namespace sw
{
    XMLElementReadResult ReputationCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<ReputationCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&ReputationCatalog::loadFaction>( "Faction" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        return result;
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
        bValid = GameDataXML::readChildrenInto( node, "Link", context, faction._listLink ) && bValid; // 연결은 상대 세력과 비율을 반드시 적는다 — 빠진 비율을 0 으로 두지 않는다
        if ( bValid == false )
        {
            context.addError( "Reputation.FactionInvalidFieldsSkipped", "faction '%#' has invalid fields - skipped", pID );
            return false;
        }
        return GameDataXML::addUnique( faction, context, *this );
    }

    ReputationState::ReputationState()
        : _eventBuffer{}
        , _pCatalog{ nullptr }
    {
    }

    void ReputationState::initialize( const ReputationCatalog& catalog )
    {
        _pCatalog = &catalog;
        _listEntry.clear();
        _eventBuffer.clear();
    }

    ReputationState::Entry& ReputationState::acquireEntry( const hashed_string& factionID )
    {
        for ( Entry& entry : _listEntry )
        {
            if ( entry._factionID == factionID )
                return entry;
        }
        const FactionDef* pFaction = _pCatalog != nullptr ? _pCatalog->find( factionID ) : nullptr;
        _listEntry.push_back( Entry{ factionID, pFaction != nullptr ? pFaction->_startValue : 0 } );
        return _listEntry.back();
    }

    optional<int32> ReputationState::computeTierIndex( const FactionDef* pFaction, int32 value )
    {
        if ( pFaction == nullptr || pFaction->_listTier.empty() )
            return nullopt;
        int32 tierIndex = 0;
        for ( size_t index = 0; index < pFaction->_listTier.size(); ++index )
        {
            if ( value >= pFaction->_listTier[index]._minValue )
                tierIndex = static_cast<int32>( index );
        }
        return tierIndex;
    }

    int64 ReputationState::applyDelta( const hashed_string& factionID, int64 delta )
    {
        const FactionDef*     pFaction = _pCatalog != nullptr ? _pCatalog->find( factionID ) : nullptr;
        Entry&                entry    = acquireEntry( factionID );
        const int32           minValue = pFaction != nullptr ? pFaction->_minValue : ReputationInternal::kUnknownMin;
        const int32           maxValue = pFaction != nullptr ? pFaction->_maxValue : ReputationInternal::kUnknownMax;
        const int32           oldValue = entry._value;
        const optional<int32> oldTier  = computeTierIndex( pFaction, oldValue );
        // 64 비트로 더한 뒤 자른다 — 미니게임 보상은 int32 끝값까지 넘기고, 읽은 값은 세력 범위 밖일 수 있다.
        entry._value                  = static_cast<int32>( MathUtil::clamp<int64>( static_cast<int64>( oldValue ) + delta, minValue, maxValue ) );
        const optional<int32> newTier = computeTierIndex( pFaction, entry._value );
        if ( newTier != oldTier )
        {
            ReputationEvent event;
            event._factionID = factionID;
            event._oldTier   = oldTier.has_value() ? pFaction->_listTier[static_cast<size_t>( *oldTier )]._name : hashed_string{};
            event._newTier   = newTier.has_value() ? pFaction->_listTier[static_cast<size_t>( *newTier )]._name : hashed_string{};
            event._value     = entry._value;
            _eventBuffer.push( event );
        }
        return static_cast<int64>( entry._value ) - oldValue;
    }

    int32 ReputationState::changeValue( const hashed_string& factionID, int32 delta )
    {
        const int64       changed  = applyDelta( factionID, delta );
        const FactionDef* pFaction = _pCatalog != nullptr ? _pCatalog->find( factionID ) : nullptr;
        if ( pFaction != nullptr && changed != 0 )
        {
            for ( const ReputationLink& link : pFaction->_listLink )
            {
                // 비율에는 상한이 없다 — int32 로 바로 바꾸면 넘친다. 반올림한 뒤 int32 범위로 자른다(연결 세력의 범위가 다시 자른다).
                const float64 linked  = static_cast<float64>( changed ) * static_cast<float64>( link._ratio );
                const float64 rounded = linked < 0.0 ? linked - 0.5 : linked + 0.5;
                const float64 limit   = static_cast<float64>( MathUtil::kMaxInt32 );
                (void)applyDelta( link._factionID, static_cast<int64>( MathUtil::clamp( rounded, -limit, limit ) ) ); // 연결 세력의 바뀐 양은 쓰지 않는다
            }
        }
        return static_cast<int32>( MathUtil::clamp<int64>( changed, -MathUtil::kMaxInt32, MathUtil::kMaxInt32 ) );
    }

    void ReputationState::setValue( const hashed_string& factionID, int32 value )
    {
        (void)applyDelta( factionID, static_cast<int64>( value ) - getValue( factionID ) ); // 바뀐 양은 쓰지 않는다. 범위 밖이면 경계에서 멈춘다
    }

    void ReputationState::advanceDay()
    {
        if ( _pCatalog == nullptr )
            return;
        for ( const FactionDef& faction : _pCatalog->getAll() )
        {
            if ( faction._dailyDecay <= 0 )
                continue;
            const int64 gap = static_cast<int64>( faction._startValue ) - getValue( faction._id );
            if ( gap != 0 )
                (void)applyDelta( faction._id, MathUtil::clamp<int64>( gap, -faction._dailyDecay, faction._dailyDecay ) ); // 바뀐 양은 쓰지 않는다
        }
    }

    int32 ReputationState::getValue( const hashed_string& factionID ) const
    {
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._factionID == factionID )
                return entry._value;
        }
        const FactionDef* pFaction = _pCatalog != nullptr ? _pCatalog->find( factionID ) : nullptr;
        return pFaction != nullptr ? pFaction->_startValue : 0;
    }

    optional<int32> ReputationState::getTierIndex( const hashed_string& factionID ) const
    {
        return computeTierIndex( _pCatalog != nullptr ? _pCatalog->find( factionID ) : nullptr, getValue( factionID ) );
    }

    hashed_string ReputationState::getTierName( const hashed_string& factionID ) const
    {
        const FactionDef*     pFaction  = _pCatalog != nullptr ? _pCatalog->find( factionID ) : nullptr;
        const optional<int32> tierIndex = computeTierIndex( pFaction, getValue( factionID ) );
        return tierIndex.has_value() ? pFaction->_listTier[static_cast<size_t>( *tierIndex )]._name : hashed_string{};
    }

    void ReputationState::pollEvents( vector<ReputationEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    void ReputationState::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 빈 id 검사는 읽기 검사(`validateRead`), 알림 비우기는 읽은 뒤 처리기가 한다
    }

    void ReputationState::validateRead( ValidationContext& context ) const
    {
        for ( size_t index = 0; index < _listEntry.size(); ++index )
        {
            const Entry& entry = _listEntry[index];
            if ( entry._factionID.empty() )
                context.addError( "reputation holds a faction without an id" );
            // 찾기(`acquireEntry` · `getValue`)는 앞의 것만 돌려준다 — 같은 세력이 둘이면 뒤의 값은 닿지 않는 채 저장에 남는다.
            for ( size_t previous = 0; previous < index; ++previous )
            {
                if ( _listEntry[previous]._factionID == entry._factionID )
                    context.addError( "reputation holds a faction twice" );
            }
        }
    }

    namespace
    {
        struct ReputationStateInternal
        {
            static void finishRead( void* pValuePointer ) { static_cast<ReputationState*>( pValuePointer )->discardEvents(); }
        };
    } // namespace

    // 평판을 칸으로 든 형식(`ReputationComponent`, 키트)의 상태 읽기도 같은 뒤처리를 받게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::ReputationState, ReputationState, &ReputationStateInternal::finishRead );
} // namespace sw

namespace sw
{
    /** @brief `ReputationCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Friendship, ReputationCatalog, SW_GAME_API, ReputationCatalog::kAssetType.withLoader( AssetTypeLoader::of<ReputationCatalog>( MemoryTag::Game ) ) );
} // namespace sw
