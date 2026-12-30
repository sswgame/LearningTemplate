#include "pch.h"

#include "Game/Samples/Hub/Server/SquadGuildEntryStore.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/Module/IServerKitLocator.h"
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    namespace
    {
        struct SquadGuildEntryStoreInternal
        {
            /** @brief 입장 기록 일이 받는 서버 키트 인터페이스입니다. */
            using Kits = ServerKitDependencies<ServerKitRequired<ServiceStore>, ServerKitOptional<>>;

            /** @brief 계정 하나의 입장 기록을 읽는 일입니다. */
            class ReadJob final : public ServiceStoreJob
            {
            public:
                ReadJob( shared_ptr<SquadGuildEntryInbox> pInbox, uint64 accountID )
                    : _pInbox{ std::move( pInbox ) }
                    , _result{}
                {
                    _result._accountID = accountID;
                }

                void complete() override
                {
                    if ( _result._bOk == SW_FALSE && isCancelled() == false ) // 종료 중 취소는 고장이 아니다
                        SW_LOG_ERROR_ID( "SquadGuild.EntryNotRead", "[SquadGuild] 계정 %# 의 길드 보스 입장 기록을 읽지 못했다", _result._accountID );
                    _pInbox->push( std::move( _result ) );
                }

            private:
                void run( ServiceReadSetConnection& connection ) override
                {
                    SquadGuildEntryRecord    record;
                    const ServiceStoreResult found = SquadGuildEntryStore::getTable().read( connection, SquadGuildEntryStoreInternal::makeRecordKey( _result._accountID ), record );
                    _result._bOk                   = ServiceStoreResultInfo::isReadAnswered( found ) ? SW_TRUE : SW_FALSE;
                    _result._progress              = std::move( record._progress );
                }

            private:
                shared_ptr<SquadGuildEntryInbox> _pInbox;
                SquadGuildEntryResult            _result;
            };

            /** @brief 입장 하나를 쓰는 일입니다 — 읽고 날짜를 넘기고 남았으면 써서 커밋한다. */
            class SpendJob final : public ServiceStoreJob
            {
            public:
                SpendJob( shared_ptr<SquadGuildEntryInbox> pInbox, uint64 accountID, PeriodicProgressRules rules, const hashed_string& allowanceID, int64 day )
                    : _pInbox{ std::move( pInbox ) }
                    , _rules{ std::move( rules ) }
                    , _result{}
                    , _allowanceID{ allowanceID }
                    , _day{ day }
                {
                    _result._accountID = accountID;
                    _result._bSpend    = SW_TRUE;
                }

                void complete() override
                {
                    if ( _result._bOk == SW_FALSE && isCancelled() == false )
                        SW_LOG_ERROR_ID( "SquadGuild.EntryNotSaved", "[SquadGuild] 계정 %# 의 길드 보스 입장을 저장하지 못해 들이지 않았다", _result._accountID );
                    _pInbox->push( std::move( _result ) );
                }

            private:
                void run( ServiceReadSetConnection& connection ) override
                {
                    const ServiceStoreResult result = ServiceCommitRunner::runStatus<ServiceStoreResult>( connection, "SquadGuild.SpendEntry",
                                                                                                          [this]( ServiceCommitAttempt& attempt )
                    { return spendOnce( attempt ); } );
                    _result._bOk                    = result == ServiceStoreResult::Ok ? SW_TRUE : SW_FALSE;
                }

                ServiceStoreResult spendOnce( ServiceCommitAttempt& attempt )
                {
                    const string             key = SquadGuildEntryStoreInternal::makeRecordKey( _result._accountID );
                    SquadGuildEntryRecord    record;
                    uint64                   version = ServiceRecord::kAbsentVersion;
                    const ServiceStoreResult found   = SquadGuildEntryStore::getTable().read( attempt, key, record, &version );
                    _result._bGranted                = SW_FALSE;
                    if ( ServiceStoreResultInfo::isReadAnswered( found ) == false )
                        return found;
                    record._progress.advanceDay( _rules, _day );
                    const bool bSpent = record._progress.trySpend( _rules, _allowanceID, 1 );
                    _result._progress = record._progress;
                    if ( bSpent == false )
                        return ServiceStoreResult::Ok;
                    ServiceTransaction transaction;
                    transaction.put( SquadGuildEntryStore::getTable(), key, record, version );
                    const ServiceStoreResult committed = attempt.commit( transaction );
                    _result._bGranted                  = committed == ServiceStoreResult::Ok ? SW_TRUE : SW_FALSE;
                    return committed;
                }

            private:
                shared_ptr<SquadGuildEntryInbox> _pInbox;
                PeriodicProgressRules            _rules;
                SquadGuildEntryResult            _result;
                hashed_string                    _allowanceID;
                int64                            _day;
            };

            /** @brief 계정 id 의 레코드 키입니다(`a` + 16자 16 진수). */
            static string makeRecordKey( uint64 accountID )
            {
                string key = "a";
                ServiceKeyUtil::appendHex64( key, accountID );
                return key;
            }

            /** @brief 지금 서 있는 저장소입니다. 없으면 오류와 실패한 답을 남기고 nullptr 입니다. */
            static ServiceStore* findStoreOrPushFailure( const shared_ptr<SquadGuildEntryInbox>& pInbox, uint64 accountID, bool bSpend )
            {
                const optional<Kits> kits = Kits::resolve( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
                if ( kits.has_value() )
                    return &kits->get<ServiceStore>();
                SW_LOG_ERROR_ID( "SquadGuild.NoStore", "[SquadGuild] 계정 %# 의 길드 보스 입장 기록을 둘 저장소가 없다 - 서버의 온라인 설정을 확인한다", accountID );
                SquadGuildEntryResult result;
                result._accountID = accountID;
                result._bSpend    = bSpend ? SW_TRUE : SW_FALSE;
                pInbox->push( std::move( result ) );
                return nullptr;
            }
        };
    } // namespace

    void SquadGuildEntryStore::requestLoad( const shared_ptr<SquadGuildEntryInbox>& pInbox, uint64 accountID )
    {
        ServiceStore* const pStore = SquadGuildEntryStoreInternal::findStoreOrPushFailure( pInbox, accountID, false );
        if ( pStore != nullptr )
            submitLoad( *pStore, pInbox, accountID );
    }

    void SquadGuildEntryStore::requestSpend( const shared_ptr<SquadGuildEntryInbox>& pInbox, uint64 accountID, const PeriodicProgressRules& rules, const hashed_string& allowanceID, int64 day )
    {
        ServiceStore* const pStore = SquadGuildEntryStoreInternal::findStoreOrPushFailure( pInbox, accountID, true );
        if ( pStore != nullptr )
            submitSpend( *pStore, pInbox, accountID, rules, allowanceID, day );
    }

    void SquadGuildEntryStore::submitLoad( ServiceStore& store, const shared_ptr<SquadGuildEntryInbox>& pInbox, uint64 accountID )
    {
        store.submit( make_unique<SquadGuildEntryStoreInternal::ReadJob>( pInbox, accountID ) );
    }

    void SquadGuildEntryStore::submitSpend( ServiceStore& store, const shared_ptr<SquadGuildEntryInbox>& pInbox, uint64 accountID, const PeriodicProgressRules& rules,
                                            const hashed_string& allowanceID, int64 day )
    {
        store.submit( make_unique<SquadGuildEntryStoreInternal::SpendJob>( pInbox, accountID, rules, allowanceID, day ) );
    }

    const ServiceRecordTable<SquadGuildEntryRecord>& SquadGuildEntryStore::getTable()
    {
        static const ServiceRecordTable<SquadGuildEntryRecord> s_table{ kTableName };
        return s_table;
    }

    SW_MODULE_PROVIDER( Engine, SquadGuildEntryStore, ISquadGuildEntryStore );
} // namespace sw
