#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushNotificationDispatcher.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsProtocol.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 기기 토큰의 역색인(`liveops_device_owner`) 키 `<제공자>.<토큰 해시 16진>` 입니다. 토큰은 키 규칙 밖 글자를 담을 수 있어 해시로 넣는다. */
        struct PushDeviceOwnerKeyShape
        {
            static constexpr const utf8* kLayout = "%s.%x";
        };
        /** @brief 기기(`liveops_device`) 키 `<계정 16진>/<제공자>.<토큰 해시 16진>` 입니다. 계정의 기기는 `makeAccountPrefix`(이 모양의 `makePrefix`)로 읽는다. 토큰은 값에 둔다. */
        struct PushDeviceKeyShape
        {
            static constexpr const utf8* kLayout = "%x/%s.%x";
        };
        using PushDeviceOwnerKey = ServiceKey<PushDeviceOwnerKeyShape>;
        using PushDeviceKey      = ServiceKey<PushDeviceKeyShape>;

        struct PushNotificationDispatcherInternal
        {
            static uint64 hashToken( string_view token ) { return Hash::compute( token.data(), token.size(), TextCase::Exact ); }

            /** @brief 역색인이 @p deviceKey 를 가리키면 지우기를 @p inoutTransaction 에 붙입니다. 다른 계정으로 옮겨 갔으면 그대로 둔다. */
            [[nodiscard]] static ServiceStoreResult stageOwnerRemoval( IServiceStoreConnection& connection, const string& ownerKey, const string& deviceKey,
                                                                       ServiceTransaction& inoutTransaction )
            {
                PushDeviceOwnerRecord    owner;
                uint64                   ownerVersion = ServiceRecord::kAbsentVersion;
                const ServiceStoreResult found        = PushNotificationDispatcher::getDeviceOwnerTable().read( connection, ownerKey, owner, &ownerVersion );
                if ( found == ServiceStoreResult::NotFound )
                    return ServiceStoreResult::Ok;
                if ( found != ServiceStoreResult::Ok )
                    return found;
                if ( owner._deviceKey == deviceKey )
                    inoutTransaction.erase( PushNotificationDispatcher::getDeviceOwnerTable(), ownerKey, ownerVersion );
                return ServiceStoreResult::Ok;
            }

            /** @brief 토픽 알림 표 키 `<…>/<창 끝 16진>/<16진 꼬리>` 에서 창 끝을 읽습니다(보존 쓸기). 모양이 다르면 false 이고 지우지 않습니다. */
            [[nodiscard]] static bool readClaimWindowEndMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                const size_t  width       = static_cast<size_t>( ServiceKeyUtil::kHexWidth );
                const string& key         = record._key;
                uint64        windowEndMs = 0;
                if ( key.size() < 2 * width + 3 || key[key.size() - width - 1] != '/' || key[key.size() - 2 * width - 2] != '/' ||
                     ServiceKeyUtil::parseHex64( string_view( key ).substr( key.size() - 2 * width - 1, width ), windowEndMs ) == false )
                    return false;
                outTime = UnixMilliseconds{ static_cast<int64>( windowEndMs ) };
                return true;
            }

            /** @brief 계정의 기기 레코드를 모두 읽습니다. 한도보다 하나 더 읽어서 넘친 것도 보이게 합니다. */
            static ServiceStoreResult listDevices( IServiceStoreConnection& connection, AccountID accountID, vector<ServiceRecord>& outListRecord )
            {
                return ServiceRecordReader::readPage( connection, PushNotificationDispatcher::getDeviceTable(), PushNotificationDispatcher::makeAccountPrefix( accountID ), "", PushLimit::kMaxDevicePerAccount + 1, SortOrder::Ascending,
                                                      outListRecord )
                    ._result;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief 저장소 스레드에서 도는 푸시 일입니다. 서비스 멤버를 만지지 않고 인자로 받은 값만 씁니다. */
        struct PushStoreRun
        {
            /** @brief 계정의 기기 목록을 읽습니다. 저장소에 문제가 있거나 손상된 레코드가 있으면 빈 목록이다 — 이 알림은 버린다(배달은 최대 한 번이다). */
            static vector<PushDeviceRegistration> readDevices( IServiceStoreConnection& connection, AccountID accountID )
            {
                vector<PushDeviceRegistration> listDevice;
                vector<ServiceRecord>          listRecord;
                if ( PushNotificationDispatcherInternal::listDevices( connection, accountID, listRecord ) != ServiceStoreResult::Ok )
                    return listDevice;
                for ( const ServiceRecord& record : listRecord )
                {
                    PushDeviceRegistration registration;
                    if ( PushNotificationDispatcher::getDeviceTable().decode( record, registration ) == false )
                    {
                        listDevice.clear();
                        return listDevice;
                    }
                    listDevice.push_back( std::move( registration ) );
                }
                return listDevice;
            }

            /** @brief 토픽 알림의 표를 "없어야 한다" 조건으로 씁니다. 쓰면 이 서버가 보낼 차례이고, 이미 있으면(Conflict) 다른 서버가 보냈다. */
            static ServiceStoreResult claimTopic( IServiceStoreConnection& connection, const string& claimKey )
            {
                ServiceTransaction transaction;
                transaction.put( PushNotificationDispatcher::getTopicClaimTable(), claimKey, ServiceRecord::kAbsentVersion );
                return ServiceCommitRunner::commitOnce( connection, transaction );
            }

            /** @brief 기기 등록 · 해지의 쓰기를 @p outTransaction 에 붙입니다(`writeDevice` 의 시도 하나). */
            static LiveOpsServiceResult stageDevice( IServiceStoreConnection& connection, AccountID accountID, const string& key, const string& ownerKey,
                                                     const PushDeviceRegistration* pRegistration, int32 maxDevicePerAccount, ServiceTransaction& outTransaction )
            {
                using Internal                                          = PushNotificationDispatcherInternal;
                const ServiceRecordTable<PushDeviceRegistration>& table = PushNotificationDispatcher::getDeviceTable();
                if ( pRegistration == nullptr )
                {
                    ServiceRecord            current;
                    const ServiceStoreResult readResult = connection.readRecord( table, key, current );
                    if ( readResult == ServiceStoreResult::NotFound )
                        return LiveOpsServiceResult::fail( OnlineError::kNotFound );
                    if ( readResult != ServiceStoreResult::Ok )
                        return LiveOpsServiceResult::fail( OnlineError::kUnavailable );
                    outTransaction.erase( table, key, current._version );
                    if ( Internal::stageOwnerRemoval( connection, ownerKey, key, outTransaction ) != ServiceStoreResult::Ok )
                        return LiveOpsServiceResult::fail( OnlineError::kUnavailable );
                }
                else
                {
                    vector<ServiceRecord> listRecord;
                    if ( Internal::listDevices( connection, accountID, listRecord ) != ServiceStoreResult::Ok )
                        return LiveOpsServiceResult::fail( OnlineError::kUnavailable );
                    bool             bReplacing = false;
                    const string*    pOldestKey = nullptr;
                    UnixMilliseconds oldest{};
                    int32            deviceCount = 0;
                    for ( const ServiceRecord& record : listRecord )
                    {
                        ++deviceCount;
                        bReplacing = bReplacing || record._key == key;
                        PushDeviceRegistration registration;
                        if ( PushNotificationDispatcher::getDeviceTable().decode( record, registration ) == false )
                            return LiveOpsServiceResult::fail( OnlineError::kUnavailable ); // 손상된 영속 레코드는 건너뛰지 않고 이 쓰기를 Unavailable 로 끝낸다
                        if ( record._key != key && ( pOldestKey == nullptr || registration._registeredMs < oldest ) )
                        {
                            pOldestKey = &record._key;
                            oldest     = registration._registeredMs;
                        }
                    }
                    const bool bEvictOldestDevice = bReplacing == false && deviceCount >= maxDevicePerAccount && pOldestKey != nullptr;
                    if ( bEvictOldestDevice )
                    {
                        outTransaction.erase( table, *pOldestKey ); // 한도를 넘었으므로 가장 오래 등록된 기기를 밀어낸다
                        for ( const ServiceRecord& record : listRecord )
                        {
                            PushDeviceRegistration evicted;
                            const bool             bEvicted = record._key == *pOldestKey && PushNotificationDispatcher::getDeviceTable().decode( record, evicted );
                            // 제공자 id 가 키 모양 밖이면 등록 때도 역색인을 쓰지 못했다 — 지울 줄이 없다
                            const optional<PushDeviceOwnerKey> evictedOwnerKey =
                                bEvicted ? PushDeviceOwnerKey::tryMake( evicted._providerID, Internal::hashToken( evicted._token ) ) : nullopt;
                            if ( evictedOwnerKey.has_value() && Internal::stageOwnerRemoval( connection, evictedOwnerKey->str(), record._key, outTransaction ) != ServiceStoreResult::Ok )
                                return LiveOpsServiceResult::fail( OnlineError::kUnavailable );
                        }
                    }
                    outTransaction.put( table, key, *pRegistration );
                    // 역색인 — 다른 계정이 이 토큰을 가졌으면 그 기기를 지우고 이 계정으로 옮긴다
                    PushDeviceOwnerRecord    owner;
                    uint64                   ownerVersion = ServiceRecord::kAbsentVersion;
                    const ServiceStoreResult ownerRead    = PushNotificationDispatcher::getDeviceOwnerTable().read( connection, ownerKey, owner, &ownerVersion );
                    if ( ownerRead != ServiceStoreResult::Ok && ownerRead != ServiceStoreResult::NotFound )
                        return LiveOpsServiceResult::fail( OnlineError::kUnavailable ); // 깨진 역색인(Corrupt)도 — 토큰이 두 계정에 남지 않게 고칠 때까지 등록하지 않는다
                    const string& previousKey = owner._deviceKey;
                    if ( ownerRead == ServiceStoreResult::Ok && previousKey != key )
                    {
                        ServiceRecord            previous;
                        const ServiceStoreResult previousRead = connection.readRecord( table, previousKey, previous );
                        if ( previousRead == ServiceStoreResult::Ok )
                            outTransaction.erase( table, previousKey, previous._version );
                        else if ( previousRead != ServiceStoreResult::NotFound )
                            return LiveOpsServiceResult::fail( OnlineError::kUnavailable );
                    }
                    outTransaction.put( PushNotificationDispatcher::getDeviceOwnerTable(), ownerKey, PushDeviceOwnerRecord{ key, {} }, ownerVersion );
                }
                return LiveOpsResult::Ok;
            }

            /**
             * @brief 기기 등록(덮어쓰기와 넘친 가장 오래된 기기 지우기)이나 해지(@p pRegistration 이 없다)를 한 트랜잭션으로 씁니다.
             * @details 등록은 토큰의 역색인(@p ownerKey)도 고친다 — 같은 토큰을 다른 계정이 가지고 있었으면 그 계정의 기기를 지운다. 기기를 넘겨받은 사람에게
             *          앞 계정의 알림이 가지 않게 한다(FCM · APNs 토큰은 기기 · 앱 설치에 붙고 계정을 모른다).
             */
            static LiveOpsServiceResult writeDevice( IServiceStoreConnection& connection, AccountID accountID, const string& key, const string& ownerKey,
                                                     const PushDeviceRegistration* pRegistration, int32 maxDevicePerAccount )
            {
                return ServiceCommitRunner::run<LiveOpsServiceResult>( connection, "Push.WriteDevice", [&]( ServiceCommitAttempt& attempt ) -> optional<LiveOpsServiceResult>
                {
                    ServiceTransaction         transaction;
                    const LiveOpsServiceResult staged = stageDevice( attempt, accountID, key, ownerKey, pRegistration, maxDevicePerAccount, transaction );
                    if ( staged != LiveOpsResult::Ok )
                        return staged;
                    const ServiceStoreResult committed = attempt.commit( transaction );
                    if ( committed == ServiceStoreResult::Conflict )
                        return nullopt; // 그사이 다른 기기가 등록됐거나 토큰이 옮겨 갔다
                    return committed == ServiceStoreResult::Ok ? LiveOpsServiceResult{ LiveOpsResult::Ok } : LiveOpsServiceResult::fail( OnlineError::kUnavailable );
                } );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    PushNotificationDispatcher::PushNotificationDispatcher()
        : _mapDelivery{}
        , _listProvider{}
        , _listResultScratch{}
        , _completionBuffer{}
        , _accountBucketMap{}
        , _settings{}
        , _stats{}
        , _deliveryIDAllocator{}
        , _store{}
    {
    }

    bool PushNotificationDispatcher::initialize( ServiceStore* pStore, const LiveOpsKitConfig& settings )
    {
        SW_ASSERT( pStore != nullptr );
        // 운영 값은 서버 설정에서 온다 — 없는 값으로 서면 기기를 하나도 못 올리거나 재시도 없이 버린다.
        const bool bDeviceOk = 0 < settings._pushMaxDevicePerAccount && settings._pushMaxDevicePerAccount <= PushLimit::kMaxDevicePerAccount;
        const bool bRateOk   = settings._pushAccountBurst > 0 && settings._pushAccountRefillIntervalMs > Duration::zero();
        if ( bDeviceOk == false || bRateOk == false || settings._pushMaxRetry <= 0 || settings._pushFirstBackoffMs <= Duration::zero() || settings._pushMaxTrackedAccountCount <= 0 )
        {
            SW_LOG_ERROR_ID( "PushNotificationDispatcher.PushDispatcherNoLimits", "PushDispatcher needs _pushMaxDevicePerAccount in 1..%# (%#), and _pushMaxRetry (%#), _pushFirstBackoffMs (%#), _pushAccountBurst (%#), _pushAccountRefillIntervalMs (%#) above zero",
                             static_cast<int32>( PushLimit::kMaxDevicePerAccount ), settings._pushMaxDevicePerAccount, settings._pushMaxRetry, settings._pushFirstBackoffMs.toMilliseconds(), settings._pushAccountBurst,
                             settings._pushAccountRefillIntervalMs.toMilliseconds() );
            return false;
        }
        _settings = settings;
        _store.linkStore( pStore );
        _accountBucketMap.initialize( settings._pushAccountBurst, settings._pushAccountRefillIntervalMs, static_cast<size_t>( settings._pushMaxTrackedAccountCount ) );
        return true;
    }

    bool PushNotificationDispatcher::registerProvider( IPushNotificationProvider* pProvider )
    {
        // 빈 id 는 알림 요청이 고를 수 없는 공급자라 함께 거절한다.
        if ( validateRegistration( pProvider, "Push notification provider", []( const IPushNotificationProvider& provider )
        { return provider.getProviderID(); } ) == false )
            return false;
        // Reject: 공급자는 설정에서 오고, 부른 쪽(키트 기동)이 false 를 받아 설정 오류로 돌려준다. 언리얼 · Godot 처럼 설정 데이터 오류는 로드 실패로 돌려주고 프로세스를 멈추지 않는다.
        if ( findProvider( pProvider->getProviderID() ) != nullptr )
        {
            reportRegistrationRejected( RegistrationResult::DuplicateName, "Push notification provider", pProvider->getProviderID(), nullptr, DuplicateNamePolicy::Reject );
            return false;
        }
        _listProvider.push_back( pProvider );
        return true;
    }

    ServiceTTLRule PushNotificationDispatcher::makeTopicClaimTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table       = PushNotificationDispatcher::getTopicClaimTable();
        rule._expireAfter = expireAfter;
        rule._pfnReadTime = &PushNotificationDispatcherInternal::readClaimWindowEndMs;
        return rule;
    }

    string PushNotificationDispatcher::makeAccountPrefix( AccountID accountID )
    {
        return PushDeviceKey::makePrefix( accountID );
    }

    ServiceStoreResult PushNotificationDispatcher::deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds /*now*/ )
    {
        using Internal = PushNotificationDispatcherInternal;
        vector<ServiceRecord>    listRecord;
        const ServiceStoreResult listed = Internal::listDevices( connection, accountID, listRecord );
        if ( listed != ServiceStoreResult::Ok )
            return listed;
        ServiceTransaction transaction; // 이 계정을 가리키는 토큰 역색인을 지운다. 읽지 못하는 옛 레코드는 역색인이 없다
        for ( const ServiceRecord& record : listRecord )
        {
            PushDeviceRegistration registration;
            if ( PushNotificationDispatcher::getDeviceTable().decode( record, registration ) == false )
                continue;
            const optional<PushDeviceOwnerKey> ownerKey = PushDeviceOwnerKey::tryMake( registration._providerID, Internal::hashToken( registration._token ) );
            if ( ownerKey.has_value() == false )
                continue; // 제공자 id 가 키 모양 밖이면 등록 때도 역색인을 쓰지 못했다
            const ServiceStoreResult staged = Internal::stageOwnerRemoval( connection, ownerKey->str(), record._key, transaction );
            if ( staged != ServiceStoreResult::Ok )
                return staged;
        }
        if ( transaction.isEmpty() == false )
        {
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
            if ( committed != ServiceStoreResult::Ok )
                return committed;
        }
        return ServiceCommitRunner::erasePrefix( connection, PushNotificationDispatcher::getDeviceTable(), makeAccountPrefix( accountID ) );
    }

    ServiceStoreResult PushNotificationDispatcher::deleteAccountWithDeliveries( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ) const
    {
        {
            ScopedLock<mutex> lock{ _deletedAccountMutex }; // 기기 표를 다 못 지운 회차에도 배달은 버린다. 다음 회차가 다시 넣어도 버릴 것이 없을 뿐이다
            _listDeletedAccount.push_back( accountID );
        }
        return deleteAccount( connection, accountID, now );
    }

    IPushNotificationProvider* PushNotificationDispatcher::findProvider( string_view providerID ) const
    {
        for ( IPushNotificationProvider* pProvider : _listProvider )
        {
            if ( pProvider->getProviderID() == providerID )
                return pProvider;
        }
        return nullptr;
    }

    bool PushNotificationDispatcher::notifyAccount( AccountID accountID, const PushNotificationMessage& message, UnixMilliseconds now )
    {
        Duration retryAfter;
        if ( _store.hasStore() == false || _accountBucketMap.tryConsume( accountID, now, retryAfter ) == false )
        {
            ++_stats._rateLimitedCount;
            return false;
        }
        _store.submit( [accountID]( IServiceStoreConnection& connection )
        { return PushStoreRun::readDevices( connection, accountID ); },
                       [this, accountID, message, now]( vector<PushDeviceRegistration>& listDevice )
        { applyDevices( accountID, message, std::move( listDevice ), now ); } );
        return true;
    }

    int32 PushNotificationDispatcher::notifyTopic( string_view topic, const PushNotificationMessage& message, UnixMilliseconds now )
    {
        int32 handedCount = 0;
        for ( IPushNotificationProvider* pProvider : _listProvider )
        {
            if ( pProvider->supportsTopics() == false )
                continue;
            const uint64 deliveryID      = _deliveryIDAllocator.allocate();
            Delivery&    delivery        = _mapDelivery[deliveryID];
            delivery._message            = message;
            delivery._topic              = string( topic );
            delivery._device._providerID = string( pProvider->getProviderID() );
            delivery._nextAttemptMs      = now.count();
            delivery._bTopic             = SW_TRUE;
            sendDelivery( deliveryID, delivery, now );
            ++handedCount;
        }
        return handedCount;
    }

    void PushNotificationDispatcher::notifyTopicOnce( string_view claimKey, string_view topic, const PushNotificationMessage& message, UnixMilliseconds now )
    {
        if ( _store.hasStore() == false || ServiceTransaction::isValidKey( claimKey ) == false )
        {
            ++_stats._topicSkippedCount;
            return;
        }
        _store.submit( [key = string( claimKey )]( IServiceStoreConnection& connection )
        { return PushStoreRun::claimTopic( connection, key ); },
                       [this, topicName = string( topic ), message, now]( ServiceStoreResult result )
        { applyTopicClaim( topicName, message, result, now ); } );
    }

    void PushNotificationDispatcher::applyTopicClaim( const string& topic, const PushNotificationMessage& message, ServiceStoreResult result, UnixMilliseconds now )
    {
        if ( result != ServiceStoreResult::Ok )
        {
            ++_stats._topicSkippedCount; // Conflict 는 다른 서버가 이미 보냈다는 뜻이다
            return;
        }
        ++_stats._topicClaimedCount;
        (void)notifyTopic( topic, message, now );
    }

    void PushNotificationDispatcher::applyDevices( AccountID accountID, const PushNotificationMessage& message, vector<PushDeviceRegistration>&& listDevice, UnixMilliseconds now )
    {
        for ( PushDeviceRegistration& device : listDevice )
        {
            if ( findProvider( device._providerID ) == nullptr )
                continue; // 이 서버 빌드에 없는 제공자이다
            const uint64 deliveryID = _deliveryIDAllocator.allocate();
            Delivery&    delivery   = _mapDelivery[deliveryID];
            delivery._message       = message;
            delivery._device        = std::move( device );
            delivery._accountID     = accountID;
            delivery._nextAttemptMs = now.count();
            sendDelivery( deliveryID, delivery, now );
        }
    }

    void PushNotificationDispatcher::sendDelivery( uint64 deliveryID, Delivery& delivery, UnixMilliseconds now )
    {
        delivery._bInFlight = SW_TRUE;
        ++_stats._sentCount;
        IPushNotificationProvider* pProvider = findProvider( delivery._device._providerID );
        if ( delivery._bTopic != SW_FALSE )
            pProvider->sendToTopic( deliveryID, delivery._topic, delivery._message, now );
        else
            pProvider->send( deliveryID, delivery._device._token, delivery._device._locale, delivery._message, now );
    }

    void PushNotificationDispatcher::update( UnixMilliseconds now )
    {
        vector<AccountID> listDeletedAccount;
        {
            ScopedLock<mutex> lock{ _deletedAccountMutex };
            listDeletedAccount.swap( _listDeletedAccount );
        }
        if ( listDeletedAccount.empty() == false ) // 보내는 중인 배달도 뺀다. 늦게 온 결과는 배달 id 를 찾지 못해 버려진다
        {
            for ( auto deliveryIt = _mapDelivery.begin(); deliveryIt != _mapDelivery.end(); )
            {
                const Delivery& delivery = deliveryIt->second;
                if ( delivery._bTopic == SW_FALSE && VectorUtil::contains( listDeletedAccount, delivery._accountID ) )
                    deliveryIt = _mapDelivery.erase( deliveryIt );
                else
                    ++deliveryIt;
            }
        }
        for ( IPushNotificationProvider* pProvider : _listProvider )
        {
            pProvider->update( now );
            _listResultScratch.clear();
            (void)pProvider->pollResults( _listResultScratch );
            for ( const PushDeliveryResult& result : _listResultScratch )
            {
                const auto deliveryIt = _mapDelivery.find( result._deliveryID );
                if ( deliveryIt == _mapDelivery.end() )
                    continue;
                Delivery& delivery  = deliveryIt->second;
                delivery._bInFlight = SW_FALSE;
                switch ( result._status )
                {
                    case PushDeliveryStatus::Delivered:
                    {
                        ++_stats._deliveredCount;
                        _mapDelivery.erase( deliveryIt );
                        break;
                    }
                    case PushDeliveryStatus::InvalidToken:
                    {
                        ++_stats._invalidTokenCount;
                        if ( delivery._bTopic == SW_FALSE )
                            unregisterDevice( delivery._accountID, delivery._device._providerID, delivery._device._token, 0 ); // 요청 태그 0은 완료가 없다
                        _mapDelivery.erase( deliveryIt );
                        break;
                    }
                    case PushDeliveryStatus::Transient:
                    case PushDeliveryStatus::RateLimited:
                    {
                        if ( ++delivery._attempt >= _settings._pushMaxRetry )
                        {
                            ++_stats._droppedCount;
                            _mapDelivery.erase( deliveryIt );
                            break;
                        }
                        if ( delivery._attempt == 1 )
                            delivery._retryBackoff = ExponentialBackoff::createWithRandomSeed( _settings._pushFirstBackoffMs );      // 배달마다 지터가 달라 한 장애의 배달이 한꺼번에 다시 가지 않는다
                        const Duration maxDelay = _settings._pushFirstBackoffMs * ( int64{ 1 } << ( _settings._pushMaxRetry - 1 ) ); // 상한은 마지막 시도의 대기다
                        const Duration backoff  = delivery._retryBackoff.takeDelay( maxDelay );
                        delivery._nextAttemptMs = ( now + ( result._retryAfter > backoff ? result._retryAfter : backoff ) ).count();
                        break;
                    }
                    case PushDeliveryStatus::Rejected:
                    {
                        ++_stats._droppedCount;
                        SW_LOG_WARNING_ID( "PushNotificationDispatcher.PushDispatcherProviderRejectedNotification", "PushDispatcher: provider '%#' rejected a notification (account %#, topic '%#')", delivery._device._providerID.c_str(), delivery._accountID,
                                           delivery._topic.c_str() );
                        _mapDelivery.erase( deliveryIt );
                        break;
                    }
                }
            }
        }
        for ( auto& [deliveryID, delivery] : _mapDelivery ) // 백오프가 끝난 배달을 다시 보낸다
        {
            if ( delivery._bInFlight == SW_FALSE && now.count() >= delivery._nextAttemptMs )
                sendDelivery( deliveryID, delivery, now );
        }
    }

    void PushNotificationDispatcher::registerDevice( AccountID accountID, const PushDeviceRegistration& registration, uint64 requestTag )
    {
        // 길이 상한(토큰 · 언어)은 `PushDeviceRegistration` 의 `PROPERTY( MaxCount )` 가 원본이다. 요청 본문 읽기(스키마 결합형)와 레코드 쓰기(기기 표의 형식)가 막으므로 여기 다시 적지 않는다.
        const bool bValid = accountID != kInvalidAccountID && PushLimit::isValidProviderID( registration._providerID ) && registration._token.empty() == false;
        if ( bValid == false || _store.hasStore() == false )
        {
            if ( requestTag != 0 )
                _completionBuffer.push( PushDeviceCompletion{ requestTag, bValid ? LiveOpsServiceResult::fail( OnlineError::kUnavailable ) : LiveOpsServiceResult::fail( OnlineError::kInvalidRequest ) } );
            return;
        }
        SecretBytes probe; // 쓰기 전에 표 형식(선언 범위)으로 쓸 수 있는지 본다 — 못 쓰는 등록을 저장 일까지 보내지 않는다
        if ( PushNotificationDispatcher::getDeviceTable().encode( registration, probe ) == false )
        {
            if ( requestTag != 0 )
                _completionBuffer.push( PushDeviceCompletion{ requestTag, LiveOpsServiceResult::fail( OnlineError::kInvalidRequest ) } ); // 쓰기가 오류 로그를 남겼다
            return;
        }
        submitDeviceWrite( accountID, registration._providerID, registration._token, optional<PushDeviceRegistration>{ registration }, requestTag );
    }

    void PushNotificationDispatcher::unregisterDevice( AccountID accountID, string_view providerID, string_view token, uint64 requestTag )
    {
        const bool bInvalidUnregister = PushLimit::isValidProviderID( providerID ) == false || token.empty() || _store.hasStore() == false;
        if ( bInvalidUnregister )
        {
            if ( requestTag != 0 )
                _completionBuffer.push( PushDeviceCompletion{ requestTag, LiveOpsServiceResult::fail( OnlineError::kInvalidRequest ) } );
            return;
        }
        submitDeviceWrite( accountID, providerID, token, nullopt, requestTag );
    }

    void PushNotificationDispatcher::submitDeviceWrite( AccountID accountID, string_view providerID, string_view token, optional<PushDeviceRegistration>&& registration, uint64 requestTag )
    {
        const uint64                       tokenHash = PushNotificationDispatcherInternal::hashToken( token );
        const optional<PushDeviceKey>      key       = PushDeviceKey::tryMake( accountID, providerID, tokenHash );
        const optional<PushDeviceOwnerKey> ownerKey  = PushDeviceOwnerKey::tryMake( providerID, tokenHash );
        if ( key.has_value() == false || ownerKey.has_value() == false )
        {
            // 제공자 id 에 '.' 이 들면 다른 제공자의 키와 겹칠 수 있다(`PushLimit::isValidProviderID` 가 먼저 막는다)
            if ( requestTag != 0 )
                _completionBuffer.push( PushDeviceCompletion{ requestTag, LiveOpsServiceResult::fail( OnlineError::kInvalidRequest ) } );
            return;
        }
        submitWrite( accountID, string( key->view() ), string( ownerKey->view() ), std::move( registration ), requestTag );
    }

    void PushNotificationDispatcher::submitWrite( AccountID accountID, string&& key, string&& ownerKey, optional<PushDeviceRegistration>&& registration, uint64 requestTag )
    {
        _store.submit( [accountID, key = std::move( key ), ownerKey = std::move( ownerKey ), registration = std::move( registration ), maxDevice = _settings._pushMaxDevicePerAccount]( IServiceStoreConnection& connection )
        { return PushStoreRun::writeDevice( connection, accountID, key, ownerKey, registration.has_value() ? &*registration : nullptr, maxDevice ); },
                       [this, requestTag]( LiveOpsServiceResult result )
        { applyWrite( requestTag, result ); } );
    }

    void PushNotificationDispatcher::applyWrite( uint64 requestTag, LiveOpsServiceResult result )
    {
        if ( requestTag != 0 )
            _completionBuffer.push( PushDeviceCompletion{ requestTag, result } );
    }
} // namespace sw

namespace sw
{
    const ServiceRecordTable<PushDeviceRegistration>& PushNotificationDispatcher::getDeviceTable()
    {
        static const ServiceRecordTable<PushDeviceRegistration> s_table{ "liveops_device" };
        return s_table;
    }

    const ServiceRecordTable<PushDeviceOwnerRecord>& PushNotificationDispatcher::getDeviceOwnerTable()
    {
        static const ServiceRecordTable<PushDeviceOwnerRecord> s_table{ "liveops_device_owner" };
        return s_table;
    }

    const ServiceIndexTable& PushNotificationDispatcher::getTopicClaimTable()
    {
        static const ServiceIndexTable s_table{ "liveops_push" };
        return s_table;
    }
} // namespace sw
