#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"

#include "Core/Algorithm/VectorUtil.h"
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
        : _catalog{}
        , _curve{}
        , _budgetPerMinute{ 1.0f }
        , _maxBudget{ 10.0f }
        , _startBudget{ 0.0f }
        , _minIntervalSeconds{ Duration::fromSeconds( 1 ) }
        , _maxIntervalSeconds{ Duration::fromSeconds( 1 ) }
        , _maxAlive{ SpawnEntryDef::kUnlimitedAlive }
        , _pacing{ SpawnPacing::Budget }
        , _bRefundOnDespawn{ SW_FALSE }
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
        _pacing             = SpawnPacing::Interval;
        _minIntervalSeconds = minInterval;
        _maxIntervalSeconds = maxInterval;
    }

    XMLElementReadResult SpawnTable::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        _catalog.clear();
        _curve._listKey.clear();
        // 적지 않은 칸은 칸 선언의 기본값(생성자의 초기값과 같다)이다. 깨진 값 · 범위 밖 값은 표 전체를 읽지 않는 오류다(자르지 않는다).
        auto [rootParams, bValid] = root.readProperties<SpawnTableRootParams>( context );
        _pacing                   = rootParams._pacing;
        _budgetPerMinute          = rootParams._budgetPerMinute;
        _maxBudget                = rootParams._maxBudget;
        _startBudget              = rootParams._startBudget;
        _bRefundOnDespawn         = rootParams._bRefund ? SW_TRUE : SW_FALSE;
        _minIntervalSeconds       = rootParams._minIntervalSeconds;
        _maxIntervalSeconds       = rootParams._maxIntervalSeconds;
        _maxAlive                 = rootParams._maxAlive;
        // 키가 없으면 곡선이 대체값을 쓴다(곡선의 계약). 모르는 이름 · 깨진 키는 오류다.
        using Element                          = XMLCatalogElement<SpawnTable>;
        static constexpr Element kArrElement[] = {
            Element::of<&SpawnTable::loadEntry>( "Entry" ),
            Element::of<&SpawnTable::loadCurve>( "Curve" ).uncounted(),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        if ( bValid == false || result.isClean() == false )
        {
            context.addError( "SpawnDirector.SpawnTableInvalidParams", "spawn table has invalid fields - not loaded" );
            _catalog.clear();
            return XMLElementReadResult::makeFailed();
        }
        return result;
    }

    bool SpawnTable::loadEntry( const XMLNode& node, ValidationContext& context )
    {
        auto [entry, bEntryRead] = XMLFields::readProperties<SpawnEntryDef>( node, context );
        if ( bEntryRead == false )
            return false;
        return GameDataXML::addUnique( entry, context, _catalog );
    }

    bool SpawnTable::loadCurve( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readFloatCurveElement( node, 0.0f, _curve, context );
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
        _listAliveCount.assign( pTable != nullptr ? pTable->getEntries().size() : 0, 0 );
        _budget       = pTable != nullptr ? pTable->getStartBudget() : 0.0f;
        _budgetScale  = 1.0f;
        _time         = 0.0f;
        _pendingIndex = constant::invalid_index::kInt32;
        _intervalTimer.start( pTable != nullptr ? pTable->getMinInterval() : Duration::zero() ); // 첫 것은 최소 간격 뒤에 나온다
        _spawnIDAllocator.restore( 1 );
        _bRefundOnDespawn = pTable != nullptr && pTable->isRefundOnDespawn() ? SW_TRUE : SW_FALSE;
    }

    void SpawnDirector::rebindTable( const SpawnTable& table )
    {
        if ( _pTable != nullptr )
            _pTable = &table;
    }

    void SpawnDirector::setAllowedTags( const vector<TagID>& listTag )
    {
        _listAllowedTag = listTag;
        if ( _pendingIndex >= 0 && isEligible( _pendingIndex ) == false )
            _pendingIndex = constant::invalid_index::kInt32;
    }

    bool SpawnDirector::isEligible( int32 entryIndex ) const
    {
        const SpawnEntryDef& entry       = _pTable->getEntries()[static_cast<size_t>( entryIndex )];
        const bool           bTimeOk     = entry._minTimeSeconds.toSecondsFloat32() <= _time;
        const bool           bCountOk    = entry.canSpawnMore( _listAliveCount[static_cast<size_t>( entryIndex )] );
        const bool           bTagOk      = _listAllowedTag.empty() || entry._listTag.empty() || entry.hasAnyTag( _listAllowedTag );
        const bool           bAffordable = _pTable->getPacing() == SpawnPacing::Interval || entry._cost <= _pTable->getMaxBudget();
        return entry._weight > 0.0f && bTimeOk && bCountOk && bTagOk && bAffordable;
    }

    void SpawnDirector::pickPending()
    {
        const vector<SpawnEntryDef>& listEntry = _pTable->getEntries();
        const optional<int32>        index     = _random.pickWeightedIndex( listEntry, [this, &listEntry]( const SpawnEntryDef& entry )
                   { return isEligible( static_cast<int32>( &entry - listEntry.data() ) ) ? entry._weight : 0.0f; } );
        _pendingIndex                          = index.has_value() ? *index : -1;
    }

    bool SpawnDirector::preparePending()
    {
        if ( _pTable->canSpawnMore( getTotalAliveCount() ) == false )
            return false;
        if ( _pendingIndex >= 0 && isEligible( _pendingIndex ) == false )
            _pendingIndex = constant::invalid_index::kInt32;
        if ( _pendingIndex < 0 )
            pickPending();
        return _pendingIndex >= 0;
    }

    void SpawnDirector::spawnPending( float32 cost )
    {
        const SpawnEntryDef& entry = _pTable->getEntries()[static_cast<size_t>( _pendingIndex )];
        ++_listAliveCount[static_cast<size_t>( _pendingIndex )];
        SpawnAlive alive;
        alive._spawnID    = _spawnIDAllocator.allocate();
        alive._entryIndex = _pendingIndex;
        _listAlive.push_back( alive );

        SpawnEvent event;
        event._kind    = SpawnEvent::Kind::Spawned;
        event._entryID = entry._id;
        event._time    = _time;
        event._cost    = cost;
        event._spawnID = alive._spawnID;
        _eventBuffer.push( event );
        _pendingIndex = constant::invalid_index::kInt32;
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
            const float32 cost = _pTable->getEntries()[static_cast<size_t>( _pendingIndex )]._cost;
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
        for ( size_t index = 0; index < _listAlive.size(); ++index )
        {
            if ( _listAlive[index]._spawnID != spawnID )
                continue;
            const int32          entryIndex = _listAlive[index]._entryIndex;
            const SpawnEntryDef& entry      = _pTable->getEntries()[static_cast<size_t>( entryIndex )];
            _listAlive.erase( _listAlive.begin() + static_cast<ptrdiff_t>( index ) );
            --_listAliveCount[static_cast<size_t>( entryIndex )];
            const float32 refund = _bRefundOnDespawn == SW_TRUE ? entry._cost : 0.0f;
            _budget              = MathUtil::min( _pTable->getMaxBudget(), _budget + refund );

            SpawnEvent event;
            event._kind    = SpawnEvent::Kind::Despawned;
            event._entryID = entry._id;
            event._time    = _time;
            event._cost    = refund;
            event._spawnID = spawnID;
            _eventBuffer.push( event );
            return true;
        }
        return false;
    }

    void SpawnDirector::pollEvents( vector<SpawnEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    int32 SpawnDirector::getAliveCount( const hashed_string& entryID ) const
    {
        const optional<int32> entryIndex = _pTable != nullptr ? _pTable->findEntryIndex( entryID ) : optional<int32>{};
        return entryIndex.has_value() ? _listAliveCount[static_cast<size_t>( *entryIndex )] : 0;
    }

    hashed_string SpawnDirector::getPendingEntry() const
    {
        return _pendingIndex >= 0 ? _pTable->getEntries()[static_cast<size_t>( _pendingIndex )]._id : hashed_string{};
    }

    void SpawnDirector::collectAliveSpawnIDs( vector<uint32>& outListSpawnID ) const
    {
        outListSpawnID.clear();
        outListSpawnID.reserve( _listAlive.size() );
        for ( const SpawnAlive& alive : _listAlive )
        {
            outListSpawnID.push_back( alive._spawnID );
        }
    }

    void SpawnDirector::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void SpawnDirector::validateRead( ValidationContext& context ) const
    {
        // 항목 수는 묶인 표(`initialize` · `rebindTable`)가 정한다 — 읽은 항목별 수 목록이 표와 다르면 거절한다
        const int32 entryCount = _pTable != nullptr ? static_cast<int32>( _pTable->getEntries().size() ) : 0;
        // 칸 사이 검사 — 항목 번호는 표 안이고, 항목별 수는 살아 있는 목록에서 센 수와 같으며(`spawnPending` · `notifyDespawned` 가 함께 바꾼다), 살아 있는 수는 표의 동시 상한을 넘지 않는다
        if ( static_cast<int32>( _listAliveCount.size() ) != entryCount || _pendingIndex >= entryCount )
        {
            context.addError( "spawn director state does not match the entry count of its table" );
            return;
        }
        const int32 maxAlive = _pTable != nullptr ? _pTable->getMaxAlive() : SpawnEntryDef::kUnlimitedAlive;
        if ( maxAlive != SpawnEntryDef::kUnlimitedAlive && getTotalAliveCount() > maxAlive )
            context.addError( "spawn director holds more alive spawns than its table allows" );
        vector<int32> listCounted( _listAliveCount.size(), 0 );
        for ( const SpawnAlive& alive : _listAlive )
        {
            if ( alive._entryIndex < 0 || alive._entryIndex >= entryCount )
            {
                context.addError( "an alive spawn names an entry outside its table" );
                return;
            }
            ++listCounted[static_cast<size_t>( alive._entryIndex )];
        }
        if ( listCounted != _listAliveCount )
            context.addError( "spawn director alive counts do not match its alive list" );
    }

} // namespace sw

namespace sw
{
    namespace
    {
        struct SpawnDirectorInternal
        {
            static void finishRead( void* pValuePointer ) { static_cast<SpawnDirector*>( pValuePointer )->discardEvents(); }
        };
    } // namespace

    // 감독을 칸으로 든 형식(`AIDirector` · 키트)의 상태 읽기도 읽기 전 알림을 버리게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::SpawnDirector, SpawnDirector, &SpawnDirectorInternal::finishRead );
} // namespace sw

namespace sw
{
    /** @brief `SpawnTable` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( SpawnTable, SpawnTable, SW_GAME_API, SpawnTable::kAssetType.withLoader( AssetTypeLoader::of<SpawnTable>( MemoryTag::Game ) ) );
} // namespace sw
