#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"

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

#include "Game/Framework/Runtime/Base/GameData/CurveDef.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool SpawnEntryDef::hasAnyTag( const vector<TagID>& listTag ) const
    {
        for ( const TagID& tag : _listTag )
        {
            if ( VectorUtil::contains( listTag, tag ) )
                return true;
        }
        return false;
    }

    SpawnTable::SpawnTable()
        : _curve{}
        , _params{}
    {
    }

    expected<int32> SpawnTable::addEntry( const SpawnEntryDef& entry )
    {
        if ( _catalog.replace( entry ) )
            return *_catalog.findIndex( entry._id );
        return _catalog.tryAdd( entry );
    }

    void SpawnTable::setIntervalPacing( Duration minInterval, Duration maxInterval )
    {
        _params._pacing      = SpawnPacing::Interval;
        _params._minInterval = minInterval;
        _params._maxInterval = maxInterval;
    }

    XMLElementReadResult SpawnTable::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        _catalog.clear();
        _curve._listKey.clear();
        // 적지 않은 칸은 칸 선언의 기본값이다. 깨진 값 · 범위 밖 값은 표 전체를 읽지 않는 오류다(자르지 않는다).
        auto [rootParams, bValid] = root.readProperties<SpawnTableRootParams>( context, &XMLFields::isChildReadByCaller );
        _params                   = rootParams;
        // 키가 없으면 곡선이 대체값을 쓴다(곡선의 계약). 모르는 이름 · 깨진 키는 오류다.
        using Element                          = XMLCatalogElement<SpawnTable>;
        static constexpr Element kArrElement[] = {
            Element::of<&SpawnTable::loadCurve>( SpawnTable::kCurveElement ).uncounted(),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows.with( kArrElement ) );
        if ( bValid == false || result.isClean() == false )
        {
            context.addError( "SpawnDirector.SpawnTableInvalidParams", "spawn table has invalid fields - not loaded" );
            _catalog.clear();
            return XMLElementReadResult::makeFailed();
        }
        return result;
    }

    bool SpawnTable::loadCurve( const XMLNode& node, ValidationContext& context )
    {
        const auto [curve, bRead] = GameDataXML::readDef<CurveDef>( node, context );
        return curve.rebuildCurve( 0.0f, _curve, context ) && bRead;
    }

    SpawnDirector::SpawnDirector()
        : _eventBuffer{}
        , _pTable{ nullptr }
    {
    }

    void SpawnDirector::initialize( const SpawnTable* pTable, uint32 seed )
    {
        _pTable = pTable;
        _random.setSeed( seed );
        _listAlive.clear();
        _listAllowedTag.clear();
        _eventBuffer.clear();
        _budget      = pTable != nullptr ? pTable->getStartBudget() : 0.0f;
        _budgetScale = 1.0f;
        _time        = 0.0f;
        _pendingID   = hashed_string{};
        _intervalTimer.start( pTable != nullptr ? pTable->getMinInterval() : Duration::zero() ); // 첫 것은 최소 간격 뒤에 나온다
        _spawnIDAllocator.restore( 1 );
        _bRefundOnDespawn = pTable != nullptr && pTable->isRefundOnDespawn() ? SW_TRUE : SW_FALSE;
    }

    void SpawnDirector::setAllowedTags( const vector<TagID>& listTag )
    {
        _listAllowedTag = listTag;
        if ( _pendingID.empty() == false && isEligible( *_pTable->findEntry( _pendingID ) ) == false )
            _pendingID = hashed_string{};
    }

    bool SpawnDirector::isEligible( const SpawnEntryDef& entry ) const
    {
        const bool bTimeOk     = entry._minTime.toSecondsFloat32() <= _time;
        const bool bCountOk    = entry.canSpawnMore( getAliveCount( entry._id ) );
        const bool bTagOk      = _listAllowedTag.empty() || entry._listTag.empty() || entry.hasAnyTag( _listAllowedTag );
        const bool bAffordable = _pTable->getPacing() == SpawnPacing::Interval || entry._cost <= _pTable->getMaxBudget();
        return entry._weight > 0.0f && bTimeOk && bCountOk && bTagOk && bAffordable;
    }

    void SpawnDirector::pickPending()
    {
        const vector<SpawnEntryDef>& listEntry = _pTable->getEntries();
        const optional<int32>        index     = _random.pickWeightedIndex( listEntry, [this]( const SpawnEntryDef& entry )
        { return isEligible( entry ) ? entry._weight : 0.0f; } );
        _pendingID                             = index.has_value() ? listEntry[static_cast<size_t>( *index )]._id : hashed_string{};
    }

    bool SpawnDirector::preparePending()
    {
        if ( _pTable->canSpawnMore( getTotalAliveCount() ) == false )
            return false;
        if ( _pendingID.empty() == false && isEligible( *_pTable->findEntry( _pendingID ) ) == false )
            _pendingID = hashed_string{};
        if ( _pendingID.empty() )
            pickPending();
        return _pendingID.empty() == false;
    }

    void SpawnDirector::spawnPending( float32 cost )
    {
        ActiveSpawn alive;
        alive._spawnID = _spawnIDAllocator.allocate();
        alive._entryID = _pendingID;
        _listAlive.push_back( alive );

        SpawnEvent event;
        event._type    = SpawnEvent::Type::Spawned;
        event._entryID = alive._entryID;
        event._time    = _time;
        event._cost    = cost;
        event._spawnID = alive._spawnID;
        _eventBuffer.push( event );
        _pendingID = hashed_string{};
    }

    Duration SpawnDirector::rollInterval()
    {
        const Duration low  = _pTable->getMinInterval();
        const Duration high = _pTable->getMaxInterval();
        return high > low ? Duration::fromSeconds( _random.nextRange( low.toSecondsFloat32(), high.toSecondsFloat32() ) ) : low;
    }

    int32 SpawnDirector::updateInterval( float32 deltaTime )
    {
        if ( deltaTime <= 0.0f )
            return 0;
        _time += deltaTime;
        // 낼 것이 없거나 상한이면 타이머를 흘리지 않는다. 자리가 나면 남은 간격부터 다시 흐른다.
        if ( preparePending() == false )
            return 0;
        _intervalTimer.update( GameSeconds{ deltaTime } );
        if ( _intervalTimer.isActive() )
            return 0;
        spawnPending( 0.0f );
        _intervalTimer.restart( rollInterval() ); // 늦은 만큼을 이어받아 빈도가 프레임률에 매이지 않는다
        return 1;
    }

    int32 SpawnDirector::update( float32 deltaTime )
    {
        const bool bValidDeltaTime = MathUtil::isFinite( deltaTime ) && deltaTime >= 0.0f;
        if ( _pTable == nullptr || bValidDeltaTime == false )
            return 0; // NaN 은 `< 0` 을 빠져 시계 · 예산을 NaN 으로 만든다
        if ( _pTable->getPacing() == SpawnPacing::Interval )
            return updateInterval( deltaTime );
        // 구간 가운데의 배율로 쌓는다 — 프레임 길이가 달라도 같은 시간이면 거의 같은 예산.
        const float32 midScale = _pTable->computeScale( _time + deltaTime * 0.5f ) * _budgetScale;
        _time += deltaTime;
        if ( _budgetScale <= 0.0f )
            return 0; // 쉬는 중 — 쌓지도 쓰지도 않는다
        _budget = MathUtil::min( _pTable->getMaxBudget(), _budget + _pTable->getBudgetPerMinute() / static_cast<float32>( constant::time::kSecondsPerMinute ) * midScale * deltaTime );

        int32 spawnCount = 0;
        while ( spawnCount < kMaxSpawnsPerUpdate && preparePending() )
        {
            const float32 cost = _pTable->findEntry( _pendingID )->_cost;
            if ( _budget < cost )
                break; // 모은다
            _budget -= cost;
            spawnPending( cost );
            ++spawnCount;
        }
        return spawnCount;
    }

    bool SpawnDirector::notifyDespawned( uint32 spawnID )
    {
        const optional<ActiveSpawn> alive = VectorUtil::extractBy<&ActiveSpawn::_spawnID>( _listAlive, spawnID );
        if ( alive.has_value() == false )
            return false;
        const float32 refund = _bRefundOnDespawn == SW_TRUE ? _pTable->findEntry( alive->_entryID )->_cost : 0.0f;
        _budget              = MathUtil::min( _pTable->getMaxBudget(), _budget + refund );

        SpawnEvent event;
        event._type    = SpawnEvent::Type::Despawned;
        event._entryID = alive->_entryID;
        event._time    = _time;
        event._cost    = refund;
        event._spawnID = spawnID;
        _eventBuffer.push( event );
        return true;
    }

    int32 SpawnDirector::getAliveCount( const hashed_string& entryID ) const
    {
        int32 aliveCount = 0;
        for ( const ActiveSpawn& alive : _listAlive )
        {
            aliveCount += alive._entryID == entryID ? 1 : 0;
        }
        return aliveCount;
    }

    hashed_string SpawnDirector::getPendingEntry() const
    {
        return _pendingID;
    }

    void SpawnDirector::collectAliveSpawnIDs( vector<uint32>& outListSpawnID ) const
    {
        outListSpawnID.clear();
        outListSpawnID.reserve( _listAlive.size() );
        for ( const ActiveSpawn& alive : _listAlive )
        {
            outListSpawnID.push_back( alive._spawnID );
        }
    }

    const SpawnEntryDef* SpawnDirector::findAliveEntry( uint32 spawnID ) const
    {
        for ( const ActiveSpawn& alive : _listAlive )
        {
            if ( alive._spawnID == spawnID )
                return _pTable->findEntry( alive._entryID );
        }
        return nullptr;
    }

    void SpawnDirector::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void SpawnDirector::validateRead( ValidationContext& context ) const
    {
        // 칸 사이 검사 — 살아 있는 것과 골라 둔 것은 묶인 표(`initialize`)의 항목이고, 살아 있는 수는 표의 동시 상한을 넘지 않는다
        const auto isKnownEntry = [this]( const hashed_string& entryID )
        { return _pTable != nullptr && _pTable->findEntry( entryID ) != nullptr; };
        if ( _pendingID.empty() == false && isKnownEntry( _pendingID ) == false )
            context.addError( "spawn director picked an entry its table does not have" );
        for ( const ActiveSpawn& alive : _listAlive )
        {
            if ( isKnownEntry( alive._entryID ) == false )
            {
                context.addError( "an alive spawn names an entry its table does not have" );
                return;
            }
        }
        const int32 maxAlive = _pTable != nullptr ? _pTable->getMaxAlive() : SpawnEntryDef::kUnlimitedAlive;
        if ( maxAlive != SpawnEntryDef::kUnlimitedAlive && getTotalAliveCount() > maxAlive )
            context.addError( "spawn director holds more alive spawns than its table allows" );
    }

    // 감독을 칸으로 든 형식(`AIDirector` · 키트)의 상태 읽기도 읽기 전 알림을 버리게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::SpawnDirector, SpawnDirector, &sw::SpawnDirector::discardEvents );

    /** @brief `SpawnTable` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( SpawnTable, SpawnTable, SW_GAME_API, SpawnTable::kAssetType.withLoader( AssetTypeLoader::of<SpawnTable>( MemoryTag::Game ) ) );
} // namespace sw
