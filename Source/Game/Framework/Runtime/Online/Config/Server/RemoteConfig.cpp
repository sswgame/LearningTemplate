#include "pch.h"

#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"

namespace sw
{
    namespace
    {
        struct RemoteConfigInternal
        {
            static constexpr int32 kMaxVariantCount = 16;
            static constexpr int32 kListPageSize    = 256;
            static constexpr int32 kMaxKeySize      = 128;

            static bool isValidValue( const RemoteConfigValue& value )
            {
                // 실수는 유한해야 한다. NaN · 무한이 설정 값으로 서버와 클라이언트의 계산에 그대로 들어간다.
                const bool bBasicOk = value._type < RemoteConfigValueType::Count && value._text.size() <= static_cast<size_t>( RemoteConfigValue::kMaxTextSize ) &&
                                      0 <= value._rolloutBasisPoints && value._rolloutBasisPoints <= RemoteConfigValue::kFullRolloutPoints && MathUtil::isFinite( value._real );
                if ( bBasicOk == false )
                    return false;
                vector<RemoteConfig::Variant> listVariant;
                return value._type != RemoteConfigValueType::Experiment || RemoteConfig::parseVariants( value._text, listVariant );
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

    ServiceStoreRead<map<string, RemoteConfig::Entry>> RemoteConfig::readTable( IServiceStoreConnection& connection )
    {
        ServiceStoreRead<map<string, Entry>> read;
        read._result = ServiceRecordReader::visitAll( connection, getTable(), string_view{}, RemoteConfigInternal::kListPageSize, [&read]( const ServiceRecord& record )
        {
            Entry entry;
            if ( RemoteConfigInternal::decodeRecord( record, entry._value ) == false )
                return true; // 깨진 줄은 없는 것으로 — 완료가 경고하지 않는다(저장소 스레드), 운영 도구가 본다
            entry._version           = record._version;
            read._value[record._key] = std::move( entry );
            return true;
        } );
        return read;
    }

    ServiceStoreRead<uint64> RemoteConfig::writeValue( IServiceStoreConnection& connection, const IServiceWriteGuard* pGuard, const string& key, const RemoteConfigValue& value,
                                                       const ServiceAuditEntry& audit, uint64 expectedVersion )
    {
        ServiceStoreRead<uint64> write;
        // 기대 버전은 부른 쪽이 본 판이라 충돌이 곧 답이다 — 시도 함수는 빈 값(다시)을 돌려주지 않는다. 실행기는 가드가 읽은 등급을 커밋 조건으로 걸려고 쓴다
        write._result = ServiceCommitRunner::run<ServiceStoreResult>( connection, "RemoteConfig.Set", [&]( ServiceCommitAttempt& attempt ) -> optional<ServiceStoreResult>
        {
            if ( pGuard == nullptr )
                SW_LOG_ERROR_ID( "RemoteConfig.WriteWithoutGuard", "원격 설정 '%#' 바꾸기에 권한 가드가 없어 거절한다", key );
            const ServiceStoreResult allowed = pGuard == nullptr ? ServiceStoreResult::NotFound : pGuard->validateAllowed( attempt );
            if ( allowed == ServiceStoreResult::NotFound )
                ServiceAuditLog::commitRejection( attempt, audit );
            if ( allowed != ServiceStoreResult::Ok )
                return allowed;
            ServiceTransaction transaction;
            transaction.put( getTable(), key, value, expectedVersion );
            // 같은 버전 위의 같은 키 바꾸기는 같은 감사 키 — 재시도가 줄을 둘 만들지 않는다
            ServiceAuditLog::stageEntry( transaction, audit, expectedVersion, Hash::compute( key.data(), key.size(), TextCase::Exact ) );
            ServiceCommitResult      info;
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( attempt, transaction, &info );
            write._value                       = info._commitVersion;
            return committed;
        } );
        return write;
    }

    RemoteConfig::RemoteConfig()
        : _mapEntry{}
        , _mapSetDuringReload{}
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

    void RemoteConfig::submitSet( ServiceStore& store, const ServiceOperator& instigator, string_view key, const RemoteConfigValue& value, ServiceAuditEntry audit )
    {
        audit._instigator          = ServiceAuditLog::makeOperatorInstigator( instigator._instigatorID ); // 행위자는 가드를 쥔 운영자다 — 부르는 쪽 글을 믿지 않는다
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
        _store.submit( [pGuard = instigator._pGuard, name = string{ key }, value, audit = std::move( audit ), expectedVersion]( IServiceStoreConnection& connection )
        { return writeValue( connection, pGuard.get(), name, value, audit, expectedVersion ); },
                       [this, name = string{ key }, value]( const ServiceStoreRead<uint64>& write )
        { onSetCompleted( write._result, name, value, write._value ); } );
    }

    bool RemoteConfig::tryGetInteger( string_view key, int64& outValue ) const
    {
        const Entry* pEntry = findEntry( key, RemoteConfigValueType::Integer );
        if ( pEntry == nullptr )
            return false;
        outValue = pEntry->_value._integer;
        return true;
    }

    bool RemoteConfig::tryGetText( string_view key, string& outValue ) const
    {
        const Entry* pEntry = findEntry( key, RemoteConfigValueType::Text );
        if ( pEntry == nullptr )
            return false;
        outValue = pEntry->_value._text;
        return true;
    }

    optional<string> RemoteConfig::findClientVisibleText( string_view key ) const
    {
        const auto entryIt = _mapEntry.find( key );
        if ( entryIt == _mapEntry.end() || entryIt->second._value._bClientVisible == SW_FALSE )
            return nullopt;
        const RemoteConfigValue& value = entryIt->second._value;
        if ( value._type == RemoteConfigValueType::Text )
            return value._text;
        if ( value._type != RemoteConfigValueType::Integer )
            return nullopt;
        optional<string> text{ std::in_place };
        StringUtil::appendNumber( *text, value._integer );
        return text;
    }

    bool RemoteConfig::isFeatureEnabled( string_view flag, uint64 accountID, bool bDefault ) const
    {
        const Entry* pEntry = findEntry( flag, RemoteConfigValueType::Flag );
        if ( pEntry == nullptr )
            return bDefault;
        if ( pEntry->_value._integer == 0 )
            return false;
        return computeRolloutBucket( flag, accountID ) < pEntry->_value._rolloutBasisPoints;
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

    bool RemoteConfig::parseVariants( string_view text, vector<Variant>& outListVariant )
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
            Variant variant;
            variant._name        = string( part.substr( 0, colon ) );
            const bool bParsed   = RemoteConfigInternal::isCodeText( variant._name ) && StringUtil::parseInt( part.substr( colon + 1 ), variant._weightBasisPoints );
            const bool bWeightOk = bParsed && 0 < variant._weightBasisPoints && variant._weightBasisPoints <= RemoteConfigValue::kFullRolloutPoints - totalWeight;
            if ( bWeightOk == false || VectorUtil::containsBy<&Variant::_name>( outListVariant, variant._name ) )
                return false;
            totalWeight += variant._weightBasisPoints;
            outListVariant.push_back( std::move( variant ) );
            if ( static_cast<int32>( outListVariant.size() ) > RemoteConfigInternal::kMaxVariantCount )
                return false;
        }
        return totalWeight == RemoteConfigValue::kFullRolloutPoints;
    }

    int32 RemoteConfig::computeRolloutBucket( string_view flag, uint64 accountID )
    {
        const uint64 hash = Hasher{}.add( flag, TextCase::Exact ).add( accountID ).finish();
        return static_cast<int32>( RandomMix::mix64( hash ) % static_cast<uint64>( RemoteConfigValue::kFullRolloutPoints ) );
    }

    const RemoteConfig::Entry* RemoteConfig::findEntry( string_view key, RemoteConfigValueType type ) const
    {
        const auto entryIt = _mapEntry.find( key );
        if ( entryIt == _mapEntry.end() || entryIt->second._value._type != type )
            return nullptr;
        return &entryIt->second;
    }

    void RemoteConfig::computeSnapshotHash()
    {
        Hasher hasher{};
        for ( const auto& [key, entry] : _mapEntry )
        {
            const RemoteConfigValue& value = entry._value;
            if ( value._bClientVisible == SW_FALSE )
                continue;
            hasher.add( key, TextCase::Exact ).add( value._type ).add( value._integer ).add( value._real ).add( value._rolloutBasisPoints ).add( value._text, TextCase::Exact );
        }
        _snapshotHash = hasher.finish();
    }

    void RemoteConfig::onReloadCompleted( ServiceStoreResult result, bool bCancelled, map<string, Entry>& inoutMapEntry )
    {
        _bReloadInFlight  = SW_FALSE;
        _lastReloadResult = result;
        // 이 다시 읽기가 도는 사이 끝난 바꾸기(지는 길에서는 이미 `_mapEntry` 에 있다)
        map<string, Entry> mapSetDuringReload;
        mapSetDuringReload.swap( _mapSetDuringReload );
        if ( result != ServiceStoreResult::Ok )
        {
            if ( bCancelled )
                return; // 저장소가 종료 중이라 취소된 첫 읽기다 — 고장이 아니므로 경고하지 않는다. 이전 값을 그대로 둔다
            SW_LOG_WARNING_ID( "RemoteConfig.ReloadFailed", "Remote config reload failed — keeping the previous values" );
            return;
        }
        _mapEntry.swap( inoutMapEntry );
        // 읽기가 그 바꾸기의 커밋보다 먼저 표를 훑었으면 읽은 값이 옛 판이다 — 키마다 버전이 높은 쪽을 남긴다(읽은 표에 없는 키는 그 뒤에 쓴 것이다)
        for ( auto& [key, entry] : mapSetDuringReload )
        {
            const auto readIt = _mapEntry.find( key );
            if ( readIt == _mapEntry.end() || readIt->second._version < entry._version )
                _mapEntry[key] = std::move( entry );
        }
        computeSnapshotHash();
    }

    void RemoteConfig::onSetCompleted( ServiceStoreResult result, const string& key, const RemoteConfigValue& value, uint64 version )
    {
        _lastSetResult = result;
        if ( result == ServiceStoreResult::NotFound )
            SW_LOG_WARNING_ID( "RemoteConfig.ChangeForbidden", "원격 설정 '%#' 바꾸기를 거절했다 — 권한이 없다", key );
        if ( result != ServiceStoreResult::Ok )
            return;
        Entry& entry   = _mapEntry[key];
        entry._value   = value;
        entry._version = version;
        if ( _bReloadInFlight == SW_TRUE )
            _mapSetDuringReload[key] = entry;
        computeSnapshotHash();
    }
} // namespace sw
