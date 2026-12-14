#include "pch.h"

#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"

#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Observability/MetricRegistry.h"

#include "Game/Framework/Runtime/Base/Random/GameRandom.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    namespace
    {
        struct RemoteConfigInternal
        {
            static constexpr FormatDesc kFormat{ "RCFW" };
            static constexpr int32      kTypeBitCount    = 3;
            static constexpr int32      kMaxVariantCount = 16;
            static constexpr int32      kListPageSize    = 256;
            static constexpr int32      kMaxKeySize      = 128;
            static constexpr int32      kMaxSnapshotKeys = 4096;

            static void writeValue( BitWriter& outWriter, const RemoteConfigValue& value )
            {
                outWriter.writeBits( static_cast<uint32>( value._type ), kTypeBitCount );
                outWriter.writeVarInt( value._integer );
                const uint64 realBits = BitUtil::doubleToBits( value._real );
                outWriter.writeUint32( static_cast<uint32>( realBits ) );
                outWriter.writeUint32( static_cast<uint32>( realBits >> 32 ) );
                ServiceKeyUtil::writeString( outWriter, value._text );
                outWriter.writeVarInt( value._rolloutBasisPoints );
                outWriter.writeBool( value._bClientVisible == SW_TRUE );
            }

            [[nodiscard]] static bool readValue( BitReader& reader, RemoteConfigValue& outValue )
            {
                outValue._type        = static_cast<RemoteConfigValueKind>( reader.readBits( kTypeBitCount ) );
                outValue._integer     = reader.readVarInt();
                const uint64 lowBits  = reader.readUint32();
                const uint64 highBits = reader.readUint32();
                const uint64 realBits = lowBits | ( highBits << 32 );
                outValue._real        = BitUtil::bitsToDouble( realBits );
                if ( ServiceKeyUtil::readString( reader, RemoteConfigValue::kMaxTextSize, outValue._text ) == false )
                    return false;
                const int64 rollout      = reader.readVarInt();
                outValue._bClientVisible = reader.readBool() ? SW_TRUE : SW_FALSE;
                // 좁히기 전에 범위를 본다. int32 로 먼저 자르면 2^32 + 100 같은 값이 100 으로 바뀌어 검사를 지난다.
                const bool bRolloutInRange = 0 <= rollout && rollout <= RemoteConfigValue::kFullRolloutPoints;
                if ( reader.hasFailed() || bRolloutInRange == false )
                    return false;
                outValue._rolloutBasisPoints = static_cast<int32>( rollout );
                return isValidValue( outValue );
            }

            static bool isValidValue( const RemoteConfigValue& value )
            {
                // 실수는 유한해야 한다. NaN · 무한이 설정 값으로 서버와 클라이언트의 계산에 그대로 들어간다.
                const bool bBasicOk = value._type <= RemoteConfigValueKind::Experiment && value._text.size() <= static_cast<size_t>( RemoteConfigValue::kMaxTextSize ) &&
                                      0 <= value._rolloutBasisPoints && value._rolloutBasisPoints <= RemoteConfigValue::kFullRolloutPoints && MathUtil::isFinite( value._real );
                if ( bBasicOk == false )
                    return false;
                vector<RemoteConfigVariant> listVariant;
                return value._type != RemoteConfigValueKind::Experiment || RemoteConfig::parseVariants( value._text, listVariant );
            }

            static bool isCodeText( string_view text )
            {
                return StringUtil::isTokenText( text, kMaxKeySize, "_" );
            }

            /** @brief 표의 레코드를 읽습니다. 깨졌거나(표가 오류 로그를 남긴다) 값 규칙 밖이면 false 입니다. */
            [[nodiscard]] static bool decodeRecord( const ServiceRecord& raw, RemoteConfigValue& outValue )
            {
                RemoteConfigValue value;
                if ( RemoteConfig::getTable().decode( raw, value ) == false || isValidValue( value ) == false )
                    return false;
                outValue = std::move( value );
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    RemoteConfigExperimentMetrics::RemoteConfigExperimentMetrics( MetricRegistry& registry )
        : _registry{ registry }
    {
    }

    bool RemoteConfigExperimentMetrics::recordExposure( const RemoteConfig& config, string_view experiment, uint64 accountID )
    {
        return add( config, experiment, accountID, "exposure" );
    }

    bool RemoteConfigExperimentMetrics::recordEvent( const RemoteConfig& config, string_view experiment, uint64 accountID, string_view eventName )
    {
        if ( RemoteConfigInternal::isCodeText( eventName ) == false )
            return false;
        return add( config, experiment, accountID, eventName );
    }

    bool RemoteConfigExperimentMetrics::add( const RemoteConfig& config, string_view experiment, uint64 accountID, string_view eventName )
    {
        string variant;
        if ( config.findVariant( experiment, accountID, variant ) == false )
            return false;
        const vector<MetricLabel> listLabel = {
            {"experiment", string( experiment )},
            {   "variant",              variant},
            {     "event",  string( eventName )}
        };
        MetricCounter* pCounter = _registry.registerCounter( "remote_config_experiment_total", "A/B experiment exposures and events per variant", listLabel );
        if ( pCounter != nullptr )
            pCounter->add();
        return true;
    }
} // namespace sw

namespace sw
{
    ServiceStoreRead<map<string, RemoteConfig::Entry>> RemoteConfig::readTable( IServiceStoreConnection& connection )
    {
        ServiceStoreRead<map<string, Entry>> read;
        string                               cursor;
        while ( true )
        {
            vector<ServiceRecord> listRecord;
            read._result = ServiceRecordReader::readPage( connection, getTable(), string_view{}, cursor, RemoteConfigInternal::kListPageSize, SortOrder::Ascending, listRecord )._result;
            if ( read._result != ServiceStoreResult::Ok )
                return read;
            for ( const ServiceRecord& record : listRecord )
            {
                Entry entry;
                if ( RemoteConfigInternal::decodeRecord( record, entry._value ) == false )
                    continue; // 깨진 줄은 없는 것으로 — 완료가 경고하지 않는다(저장소 스레드), 운영 도구가 본다
                entry._version           = record._version;
                read._value[record._key] = std::move( entry );
            }
            if ( static_cast<int32>( listRecord.size() ) < RemoteConfigInternal::kListPageSize )
                return read;
            cursor = listRecord.back()._key;
        }
    }

    ServiceStoreRead<uint64> RemoteConfig::writeValue( IServiceStoreConnection& connection, const string& key, const RemoteConfigValue& value, const ServiceAuditEntry& audit,
                                                       uint64 expectedVersion )
    {
        ServiceTransaction transaction;
        transaction.put( getTable(), key, value, expectedVersion );
        // 같은 버전 위의 같은 키 바꾸기는 같은 감사 키 — 재시도가 줄을 둘 만들지 않는다
        ServiceAuditLog::stageEntry( transaction, audit, expectedVersion, Hash::compute( key.data(), key.size(), TextCase::Exact ) );
        ServiceCommitInfo        info;
        ServiceStoreRead<uint64> write;
        write._result = ServiceCommitRunner::commitOnce( connection, transaction, &info );
        write._value  = info._commitVersion;
        return write;
    }
} // namespace sw

namespace sw
{
    RemoteConfig::RemoteConfig()
        : _mapEntry{}
        , _snapshotHash{ 0 }
        , _store{}
        , _lastReloadResult{ ServiceStoreResult::Ok }
        , _lastSetResult{ ServiceStoreResult::Ok }
        , _bReloadInFlight{ SW_FALSE }
        , _reserved{ 0 }
    {
        computeSnapshotHash();
    }

    RemoteConfig::~RemoteConfig() = default;

    void RemoteConfig::requestReload( ServiceStore& store )
    {
        // 저장소가 주기(60 초)보다 느리면 표 전체 읽기가 주기마다 쌓이고, 저장소 스레드 여럿(SQL 풀)이 거꾸로 끝내면 옛 표가 새 표를 덮는다
        if ( _bReloadInFlight == SW_TRUE )
            return;
        _bReloadInFlight = SW_TRUE;
        _store.linkStore( &store ); // 부르는 쪽이 저장소를 넘긴다 — 같은 저장소다
        _store.submit( []( IServiceStoreConnection& connection )
        { return readTable( connection ); },
                       [this]( ServiceStoreRead<map<string, Entry>>& read, ServiceStoreCompletion completion )
        { onReloadCompleted( read._result, completion.isCancelled(), read._value ); } );
    }

    void RemoteConfig::submitSet( ServiceStore& store, string_view key, const RemoteConfigValue& value, const ServiceAuditEntry& audit )
    {
        const bool bRejectedChange = isValidKey( key ) == false || RemoteConfigInternal::isValidValue( value ) == false || ServiceAuditLog::isValidEntry( audit ) == false;
        if ( bRejectedChange )
        {
            SW_LOG_WARNING_ID( "RemoteConfig.ChangeRejected", "Rejected remote config change '%#' — invalid key, value or audit entry", key );
            _lastSetResult = ServiceStoreResult::Invalid;
            return;
        }
        const auto   entryIt         = _mapEntry.find( key );
        const uint64 expectedVersion = entryIt == _mapEntry.end() ? ServiceRecord::kAbsentVersion : entryIt->second._version;
        _store.linkStore( &store );
        _store.submit( [name = string{ key }, value, audit, expectedVersion]( IServiceStoreConnection& connection )
        { return writeValue( connection, name, value, audit, expectedVersion ); },
                       [this, name = string{ key }, value]( const ServiceStoreRead<uint64>& write )
        { onSetCompleted( write._result, name, value, write._value ); } );
    }

    bool RemoteConfig::findInteger( string_view key, int64& outValue ) const
    {
        const Entry* pEntry = findEntry( key, RemoteConfigValueKind::Integer );
        if ( pEntry == nullptr )
            return false;
        outValue = pEntry->_value._integer;
        return true;
    }

    bool RemoteConfig::findReal( string_view key, float64& outValue ) const
    {
        const Entry* pEntry = findEntry( key, RemoteConfigValueKind::Real );
        if ( pEntry == nullptr )
            return false;
        outValue = pEntry->_value._real;
        return true;
    }

    bool RemoteConfig::findText( string_view key, string& outValue ) const
    {
        const Entry* pEntry = findEntry( key, RemoteConfigValueKind::Text );
        if ( pEntry == nullptr )
            return false;
        outValue = pEntry->_value._text;
        return true;
    }

    bool RemoteConfig::isFeatureEnabled( string_view flag, uint64 accountID, bool bDefault ) const
    {
        const Entry* pEntry = findEntry( flag, RemoteConfigValueKind::Flag );
        if ( pEntry == nullptr )
            return bDefault;
        if ( pEntry->_value._integer == 0 )
            return false;
        return computeRolloutBucket( flag, accountID ) < pEntry->_value._rolloutBasisPoints;
    }

    void RemoteConfig::writeClientSnapshot( BitWriter& outWriter ) const
    {
        uint64 visibleCount = 0;
        for ( const auto& [key, entry] : _mapEntry )
        {
            if ( entry._value._bClientVisible == SW_TRUE )
                ++visibleCount;
            (void)key;
        }
        RemoteConfigInternal::kFormat.writeVersion( outWriter );
        outWriter.writeVarUint( visibleCount );
        for ( const auto& [key, entry] : _mapEntry )
        {
            if ( entry._value._bClientVisible == SW_FALSE )
                continue;
            ServiceKeyUtil::writeString( outWriter, key );
            RemoteConfigInternal::writeValue( outWriter, entry._value );
        }
    }

    bool RemoteConfig::readClientSnapshot( BitReader& reader )
    {
        if ( RemoteConfigInternal::kFormat.readVersion( reader ) == false )
            return false;
        const uint64 count = reader.readVarUint();
        if ( count > static_cast<uint64>( RemoteConfigInternal::kMaxSnapshotKeys ) )
            return false;
        map<string, Entry> mapEntry;
        for ( uint64 index = 0; index < count; ++index )
        {
            string key;
            Entry  entry;
            if ( ServiceKeyUtil::readString( reader, RemoteConfigInternal::kMaxKeySize, key ) == false || isValidKey( key ) == false )
                return false;
            if ( RemoteConfigInternal::readValue( reader, entry._value ) == false )
                return false;
            mapEntry[key] = std::move( entry );
        }
        if ( reader.hasFailed() )
            return false;
        _mapEntry.swap( mapEntry );
        computeSnapshotHash();
        return true;
    }

    const ServiceRecordTable<RemoteConfigValue>& RemoteConfig::getTable()
    {
        static const ServiceRecordTable<RemoteConfigValue> s_table{ "remote_config" };
        return s_table;
    }

    bool RemoteConfig::isValidKey( string_view key )
    {
        return StringUtil::isTokenText( key, RemoteConfigInternal::kMaxKeySize, "_." );
    }

    bool RemoteConfig::parseVariants( string_view text, vector<RemoteConfigVariant>& outListVariant )
    {
        outListVariant.clear();
        int32 totalWeight = 0;
        while ( text.empty() == false )
        {
            const size_t      separator = text.find( ';' );
            const string_view part      = text.substr( 0, separator );
            text                        = separator == string_view::npos ? string_view{} : text.substr( separator + 1 );
            const size_t colon          = part.find( ':' );
            if ( colon == string_view::npos )
                return false;
            RemoteConfigVariant variant;
            variant._name        = string( part.substr( 0, colon ) );
            const bool bParsed   = RemoteConfigInternal::isCodeText( variant._name ) && StringUtil::parseInt( part.substr( colon + 1 ), variant._weightBasisPoints );
            const bool bWeightOk = bParsed && 0 < variant._weightBasisPoints && variant._weightBasisPoints <= RemoteConfigValue::kFullRolloutPoints - totalWeight;
            if ( bWeightOk == false )
                return false;
            for ( const RemoteConfigVariant& existing : outListVariant )
            {
                if ( existing._name == variant._name )
                    return false;
            }
            totalWeight += variant._weightBasisPoints;
            outListVariant.push_back( std::move( variant ) );
            if ( static_cast<int32>( outListVariant.size() ) > RemoteConfigInternal::kMaxVariantCount )
                return false;
        }
        return totalWeight == RemoteConfigValue::kFullRolloutPoints;
    }

    bool RemoteConfig::findVariant( string_view experiment, uint64 accountID, string& outVariant ) const
    {
        const Entry* pEntry = findEntry( experiment, RemoteConfigValueKind::Experiment );
        if ( pEntry == nullptr )
            return false;
        vector<RemoteConfigVariant> listVariant;
        if ( parseVariants( pEntry->_value._text, listVariant ) == false )
            return false; // 읽기와 쓰기가 검사했으므로 생기지 않는다
        const optional<int32> index = GameRandom::findWeightedIndex( listVariant, []( const RemoteConfigVariant& variant )
        { return variant._weightBasisPoints; }, computeRolloutBucket( experiment, accountID ) );
        if ( index.has_value() == false )
            return false;
        outVariant = listVariant[static_cast<size_t>( *index )]._name;
        return true;
    }

    int32 RemoteConfig::computeRolloutBucket( string_view flag, uint64 accountID )
    {
        const uint64 hash = Hasher{}.add( flag, TextCase::Exact ).add( accountID ).finish();
        return static_cast<int32>( RandomMix::mix64( hash ) % static_cast<uint64>( RemoteConfigValue::kFullRolloutPoints ) );
    }

    const RemoteConfig::Entry* RemoteConfig::findEntry( string_view key, RemoteConfigValueKind type ) const
    {
        const auto entryIt = _mapEntry.find( key );
        if ( entryIt == _mapEntry.end() || entryIt->second._value._type != type )
            return nullptr;
        return &entryIt->second;
    }

    void RemoteConfig::computeSnapshotHash()
    {
        BitWriter writer;
        writeClientSnapshot( writer );
        const vector<uint8>& bytes = writer.getBytes();
        _snapshotHash              = Hash::compute( reinterpret_cast<const utf8*>( bytes.data() ), static_cast<size_t>( writer.getByteCount() ) );
    }

    void RemoteConfig::onReloadCompleted( ServiceStoreResult result, bool bCancelled, map<string, Entry>& inoutMapEntry )
    {
        _bReloadInFlight  = SW_FALSE;
        _lastReloadResult = result;
        if ( result != ServiceStoreResult::Ok )
        {
            if ( bCancelled )
                return; // 저장소가 종료 중이라 취소된 첫 읽기다 — 고장이 아니므로 경고하지 않는다. 이전 값을 그대로 둔다
            SW_LOG_WARNING_ID( "RemoteConfig.ReloadFailed", "Remote config reload failed — keeping the previous values" );
            return;
        }
        _mapEntry.swap( inoutMapEntry );
        computeSnapshotHash();
    }

    void RemoteConfig::onSetCompleted( ServiceStoreResult result, const string& key, const RemoteConfigValue& value, uint64 version )
    {
        _lastSetResult = result;
        if ( result != ServiceStoreResult::Ok )
            return;
        Entry& entry   = _mapEntry[key];
        entry._value   = value;
        entry._version = version;
        computeSnapshotHash();
    }
} // namespace sw
