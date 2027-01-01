#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/GuildStoreRecord.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialCounts.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheRecordTable.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 친구 · 막음 줄(`social_link`) 키 `<주인>/<상대>` 입니다. */
        constexpr utf8 kSocialLinkKeyLayout[] = "%x/%x";
        /** @brief 막음 역색인(`social_blocked_by`) 키 `<막힌 사람>/<막은 사람>` 입니다. 줄 `<주인>/<상대>` 의 칸을 뒤집은 것이다. */
        constexpr utf8 kSocialBlockedByKeyLayout[] = "%x/%x";
        /** @brief 캐시 접속 상태 키 `social/rp/<계정 16진>` 입니다. */
        constexpr utf8 kSocialPresenceKeyLayout[] = "social/rp/%x";
        /** @brief 관계 개수(`social_count`) 키 `<계정 16진>` 입니다. */
        constexpr utf8 kSocialCountKeyLayout[] = "%x";
        using SocialLinkKey                    = ServiceKey<kSocialLinkKeyLayout>;
        using SocialBlockedByKey               = ServiceKey<kSocialBlockedByKeyLayout>;
        using SocialPresenceKey                = ServiceKey<kSocialPresenceKeyLayout>;
        using SocialCountKey                   = ServiceKey<kSocialCountKeyLayout>;

        /** @brief 관계 · 개수 레코드의 읽기 · 쓰기와 탈퇴 정리 도우미입니다. */
        struct SocialLogicInternal
        {
            static constexpr Duration kPresenceTTL          = Duration::fromMilliseconds( 90000 );
            static constexpr Duration kPresenceRefresh      = Duration::fromMilliseconds( 30000 );
            static constexpr Duration kLinkLoadRetry        = Duration::fromMilliseconds( 5000 ); ///< 실패한 관계 읽기를 다시 맡기는 간격(저장소 장애 동안 틱마다 계정 수만큼 읽지 않게)
            static constexpr size_t   kPresenceRefreshBatch = 256;                                ///< 한 틱에 연장하는 접속 상태 수. 함께 들어온 계정의 쓰기가 한 틱에 몰리지 않게 한다(`CacheAccountPresence` 와 같은 상한)
            static constexpr size_t   kLinkLoadRetryBatch   = 64;                                 ///< 한 틱에 다시 맡기는 관계 읽기 수. 장애가 풀린 저장소에 접속자 전원의 읽기가 한꺼번에 가지 않게 한다

            static SocialLinkStoreRecord encodeLink( SocialLinkState state, UnixMilliseconds since )
            {
                SocialLinkStoreRecord record;
                record._state = state;
                record._since = since;
                return record;
            }

            [[nodiscard]] static bool decodeLink( const ServiceRecord& raw, SocialLinkState& outState, UnixMilliseconds& outSince )
            {
                SocialLinkStoreRecord record;
                if ( SocialLogic::getLinkTable().decode( raw, record ) == false || record._state == SocialLinkState::Count )
                    return false;
                outState = record._state;
                outSince = record._since;
                return true;
            }

            /** @brief 읽히지 않는 관계 · 개수 레코드를 알립니다. 그 계정의 소셜 호출은 레코드를 고칠 때까지 실패한다(막음 · 상한을 없는 것으로 읽지 않는다). */
            static void reportCorrupt( const ServiceRecord& raw )
            {
                SW_LOG_ERROR_ID( "SocialLogic.RecordCorrupt", "SocialLogic: 레코드 '%#' 를 읽지 못한다 - 고칠 때까지 그 계정의 소셜 호출은 실패한다", raw._key );
            }

            /** @brief 줄 @p raw 의 상태입니다. 없는 줄은 None 이고, 읽히지 않으면 알리고 false 다(None 으로 읽으면 막음이 빠진다). */
            [[nodiscard]] static bool readLinkState( const ServiceRecord& raw, SocialLinkState& outState )
            {
                outState = SocialLinkState::None;
                UnixMilliseconds since;
                if ( raw._version == ServiceRecord::kAbsentVersion || decodeLink( raw, outState, since ) )
                    return true;
                reportCorrupt( raw );
                return false;
            }

            /** @brief 개수 레코드 @p raw 입니다. 없으면 0 이고, 읽히지 않으면 알리고 false 다(0 으로 읽으면 상한이 초기화된다). */
            [[nodiscard]] static bool readCounts( const ServiceRecord& raw, SocialCounts& outCounts )
            {
                outCounts = SocialCounts{};
                if ( raw._version == ServiceRecord::kAbsentVersion || SocialLogic::getCountTable().decode( raw, outCounts ) )
                    return true;
                reportCorrupt( raw );
                return false;
            }

            static void addCounts( SocialCounts& inoutCounts, const SocialCounts& delta )
            {
                inoutCounts._friendCount   = MathUtil::max( 0, inoutCounts._friendCount + delta._friendCount );
                inoutCounts._incomingCount = MathUtil::max( 0, inoutCounts._incomingCount + delta._incomingCount );
                inoutCounts._outgoingCount = MathUtil::max( 0, inoutCounts._outgoingCount + delta._outgoingCount );
                inoutCounts._blockedCount  = MathUtil::max( 0, inoutCounts._blockedCount + delta._blockedCount );
            }

            /** @brief 레코드를 읽습니다. 저장소를 쓸 수 없으면 false 를 반환하고, 레코드가 없는 것은 true 이며 버전이 `kAbsentVersion` 입니다. */
            [[nodiscard]] static bool readOrAbsent( IServiceStoreConnection& connection, const hashed_string& table, string_view key, ServiceRecord& outRecord )
            {
                const ServiceStoreResult result = connection.readRecord( table, key, outRecord );
                return ServiceStoreResultInfo::isReadAnswered( result );
            }

            /** @brief @p ownerID 가 @p otherID 를 막았는지 줄 `<주인>/<상대>` 에서 읽습니다. 저장소를 못 읽거나 줄이 깨졌으면 Unknown 입니다. */
            [[nodiscard]] static AccountBlockState readBlockState( IServiceStoreConnection& connection, AccountID ownerID, AccountID otherID )
            {
                ServiceRecord   link;
                SocialLinkState state = SocialLinkState::None;
                const bool      bRead = readOrAbsent( connection, SocialLogic::getLinkTable(), SocialLinkKey{ ownerID, otherID }.view(), link ) && readLinkState( link, state );
                return bRead ? SocialCounts::toBlockState( state ) : AccountBlockState::Unknown;
            }

            /** @brief 줄 `<주인 @p ownerID>/<상대 @p otherID>` 의 새 상태를 트랜잭션에 붙입니다. 상태가 같으면 아무것도 쓰지 않습니다. */
            static void stageLink( ServiceTransaction& inoutTransaction, AccountID ownerID, AccountID otherID, const ServiceRecord& record, SocialLinkState oldState,
                                   SocialLinkState newState, UnixMilliseconds now )
            {
                const SocialLinkKey key{ ownerID, otherID };
                const bool          bWasBlocked = oldState == SocialLinkState::Blocked;
                const bool          bBlocked    = newState == SocialLinkState::Blocked;
                if ( bWasBlocked != bBlocked ) // 막음이 서거나 풀릴 때 역색인을 같은 트랜잭션에서 맞춘다
                {
                    if ( bBlocked )
                        inoutTransaction.put( SocialLogic::getBlockedByTable(), SocialBlockedByKey{ otherID, ownerID }.view() );
                    else
                        inoutTransaction.erase( SocialLogic::getBlockedByTable(), SocialBlockedByKey{ otherID, ownerID }.view() );
                }
                if ( newState == SocialLinkState::None )
                {
                    if ( record._version != ServiceRecord::kAbsentVersion )
                        inoutTransaction.erase( SocialLogic::getLinkTable(), key.view(), record._version );
                    return;
                }
                if ( newState != oldState )
                    inoutTransaction.put( SocialLogic::getLinkTable(), key.view(), encodeLink( newState, now ), record._version );
            }

            /** @brief 개수 변화를 트랜잭션에 붙입니다. 바뀌지 않은 개수(상한 판정의 근거)의 버전 조건은 읽기 집합 연결(`ServiceReadSetConnection`)이 붙인다. */
            static void stageCounts( ServiceTransaction& inoutTransaction, const string& key, const ServiceRecord& record, SocialCounts counts, const SocialCounts& delta )
            {
                if ( delta.isZero() )
                    return;
                addCounts( counts, delta );
                inoutTransaction.put( SocialLogic::getCountTable(), key, counts, record._version );
            }

            /** @brief 상대 @p otherID 의 상태가 나를 향해 @p otherState 일 때 상대 개수의 변화입니다. */
            static SocialCounts makeOtherDelta( SocialLinkState otherState )
            {
                SocialCounts delta;
                delta._friendCount   = otherState == SocialLinkState::Friend ? -1 : 0;
                delta._outgoingCount = otherState == SocialLinkState::Outgoing ? -1 : 0;
                delta._incomingCount = otherState == SocialLinkState::Incoming ? -1 : 0;
                delta._blockedCount  = otherState == SocialLinkState::Blocked ? -1 : 0;
                return delta;
            }

            /**
             * @brief 지운 계정 @p selfID 와 @p otherID 사이의 줄을 지웁니다. 내 줄 @p pSelfLink(없으면 nullptr)와 상대 줄 `<상대>/<나>` 를 지우고 상대 개수를 고치며 역색인을 맞춥니다.
             */
            static ServiceStoreResult removePair( IServiceStoreConnection& connection, AccountID selfID, AccountID otherID, const ServiceRecord* pSelfLink )
            {
                using Internal               = SocialLogicInternal;
                const SocialLinkKey selfKey  = SocialLinkKey{ selfID, otherID };
                const SocialLinkKey otherKey = SocialLinkKey{ otherID, selfID };
                const string        countKey = SocialCountKey{ otherID }.str();
                ServiceRecord       otherLink;
                ServiceRecord       otherCount;
                if ( Internal::readOrAbsent( connection, SocialLogic::getLinkTable(), otherKey.view(), otherLink ) == false ||
                     Internal::readOrAbsent( connection, SocialLogic::getCountTable(), countKey, otherCount ) == false )
                    return ServiceStoreResult::Unavailable;
                SocialLinkState selfState  = SocialLinkState::None;
                SocialLinkState otherState = SocialLinkState::None;
                SocialCounts    counts;
                // 지운 계정의 깨진 줄은 깨진 키처럼 지우기만 하고, 막음이었을 수 있어 역색인도 지운다.
                const bool bSelfBroken = pSelfLink != nullptr && Internal::readLinkState( *pSelfLink, selfState ) == false;
                // 상대의 깨진 줄 · 개수로는 무엇을 덜지 모른다. 0 에서 다시 세지 않고 탈퇴 정리를 실패로 돌려 재시도 대기열에 남긴다.
                if ( Internal::readLinkState( otherLink, otherState ) == false || Internal::readCounts( otherCount, counts ) == false )
                    return ServiceStoreResult::Corrupt;
                ServiceTransaction transaction;
                if ( pSelfLink != nullptr )
                    transaction.erase( SocialLogic::getLinkTable(), selfKey.view(), pSelfLink->_version );
                if ( otherLink._version != ServiceRecord::kAbsentVersion )
                    transaction.erase( SocialLogic::getLinkTable(), otherKey.view(), otherLink._version );
                Internal::stageCounts( transaction, countKey, otherCount, counts, makeOtherDelta( otherState ) );
                if ( selfState == SocialLinkState::Blocked || bSelfBroken )
                    transaction.erase( SocialLogic::getBlockedByTable(), SocialBlockedByKey{ otherID, selfID }.view() );
                if ( otherState == SocialLinkState::Blocked || pSelfLink == nullptr )
                    transaction.erase( SocialLogic::getBlockedByTable(), SocialBlockedByKey{ selfID, otherID }.view() );
                return ServiceCommitRunner::commitOnce( connection, transaction );
            }

            /**
             * @brief 표 @p table 에서 `<@p selfID>/` 로 시작하는 줄이 없어질 때까지 앞 쪽을 다시 읽으며 줄마다 짝(`removePair`)을 지웁니다.
             * @details @p bSelfLink 면 읽은 줄이 내 관계 줄이라 짝 지우기에 함께 넘긴다(역색인 줄은 아니다). 키가 깨진 줄은 그 줄만 지운다(지운 계정의 줄이다).
             */
            template <typename TKey, typename TTable>
            static ServiceStoreResult removeListedPairs( IServiceStoreConnection& connection, const TTable& table, AccountID selfID, bool bSelfLink, vector<AccountID>* pOutListCounterpart )
            {
                constexpr int32 kPage  = 64;
                const string    prefix = TKey::makePrefix( selfID );
                while ( true )
                {
                    vector<ServiceRecord>    listRecord;
                    const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, table, prefix, "", kPage, SortOrder::Ascending, listRecord )._result;
                    if ( listed != ServiceStoreResult::Ok || listRecord.empty() )
                        return listed;
                    for ( const ServiceRecord& record : listRecord )
                    {
                        AccountID          parsedID = kInvalidAccountID; // 열거 접두로 고른 줄이라 첫 칸은 selfID 다
                        AccountID          otherID  = kInvalidAccountID;
                        ServiceStoreResult erased   = ServiceStoreResult::Ok;
                        if ( TKey::tryParse( record._key, parsedID, otherID ) == false )
                        {
                            ServiceTransaction broken;
                            broken.erase( table, record._key, record._version );
                            erased = ServiceCommitRunner::commitOnce( connection, broken );
                        }
                        else
                        {
                            erased = removePair( connection, selfID, otherID, bSelfLink ? &record : nullptr );
                            if ( erased == ServiceStoreResult::Ok && pOutListCounterpart != nullptr )
                                pOutListCounterpart->push_back( otherID );
                        }
                        if ( erased != ServiceStoreResult::Ok )
                            return erased;
                    }
                }
            }
        };

        /** @brief 관계 바꾸기 하나의 판정과 상대입니다. */
        struct SocialLinkResult
        {
            SocialLinkDecision _decision{};
            AccountID          _otherID{ kInvalidAccountID }; ///< 이름으로 신청했으면 찾은 계정이다
        };

        /** @brief 관계 바꾸기 하나를 처리합니다. 이름으로 신청했으면 이름 인덱스를 읽고, 두 줄과 두 개수를 읽어 규칙으로 정한 뒤 버전 조건으로 씁니다. 충돌이 나면 다시 읽고 다시 시도합니다. */
        class SocialLinkStoreJobs final
        {
        public:
            SocialLinkStoreJobs( const SocialLinkSettings& policy, const IAccountNameIndex* pNameIndex, SocialLinkOperation operation, AccountID accountID, AccountID otherID, string_view displayName,
                                 UnixMilliseconds now )
                : _decision{}
                , _displayName{ displayName }
                , _policy{ policy }
                , _pNameIndex{ pNameIndex }
                , _accountID{ accountID }
                , _otherID{ otherID }
                , _now{ now }
                , _operation{ operation }
            {
            }

            /** @brief 저장소 스레드에서 관계를 바꾸고 결정과 상대 계정을 넘깁니다. 한 번 쓰고 버린다. */
            SocialLinkResult run( IServiceStoreConnection& connection )
            {
                runAttempts( connection );
                return SocialLinkResult{ _decision, _otherID };
            }

        private:
            void runAttempts( IServiceStoreConnection& connection )
            {
                if ( _displayName.empty() == false && resolveName( connection ) == false )
                    return;
                const bool bOpeningByID = _displayName.empty() && isOpeningOperation();
                if ( bOpeningByID && verifyTarget( connection ) == false )
                    return;
                // 두 링크 · 두 개수를 읽어 정한다 — 쓰지 않는 쪽(바뀌지 않은 상대 링크)도 판단의 근거라 시도의 읽기 집합이 모두 커밋 조건으로 건다.
                const ServiceStoreResult result = ServiceCommitRunner::runStatus<ServiceStoreResult>( connection, "Social.Link", [this]( ServiceCommitAttempt& attempt )
                { return runOnce( attempt ); } );
                if ( result == ServiceStoreResult::Ok )
                    return;
                _decision         = SocialLinkDecision{};
                _decision._result = SocialServiceResult::fail( result == ServiceStoreResult::Conflict ? OnlineError::kBusy : OnlineError::kUnavailable );
            }

            /** @brief 이름으로 계정 id 를 찾습니다. 못 찾으면 결과를 적고 false 를 반환합니다. */
            [[nodiscard]] bool resolveName( IServiceStoreConnection& connection )
            {
                AccountIdentity          identity;
                const ServiceStoreResult found = _pNameIndex != nullptr ? _pNameIndex->readIdentityByDisplayName( connection, _displayName, identity )
                                                                        : ServiceStoreResult::NotFound;
                if ( found != ServiceStoreResult::Ok )
                {
                    _decision._result = SocialServiceResult::fail( found == ServiceStoreResult::NotFound ? OnlineError::kNotFound : OnlineError::kUnavailable );
                    return false;
                }
                _otherID = identity._accountID;
                if ( _otherID == _accountID || _otherID == kInvalidAccountID )
                {
                    _decision._result = SocialServiceResult::fail( OnlineError::kInvalidRequest );
                    return false;
                }
                return true;
            }

            /** @brief 관계가 없던 상대에게 줄을 새로 만들 수 있는 바꾸기(신청 · 차단)이면 true 입니다. */
            bool isOpeningOperation() const { return _operation == SocialLinkOperation::Request || _operation == SocialLinkOperation::Block; }

            /**
             * @brief 계정 id 로 받은 상대가 있는 계정인지 봅니다. 없으면 결과를 적고 false 를 반환합니다.
             * @details 없는 id 에 쓴 관계 · 개수 줄은 탈퇴 정리가 돌 계정이 없어 영영 남는다. 이름 색인이 없으면(계정 키트 없이 선 조립) 확인할 수 없어 NotFound 다.
             */
            [[nodiscard]] bool verifyTarget( IServiceStoreConnection& connection )
            {
                AccountIdentity          identity;
                const ServiceStoreResult found = _pNameIndex != nullptr ? _pNameIndex->readIdentity( connection, _otherID, identity ) : ServiceStoreResult::NotFound;
                if ( found == ServiceStoreResult::Ok )
                    return true;
                _decision._result = SocialServiceResult::fail( found == ServiceStoreResult::NotFound ? OnlineError::kNotFound : OnlineError::kUnavailable );
                return false;
            }

            /** @brief 읽고, 정하고, 커밋합니다. 쓸 것이 없으면 Ok 이며 결정의 결과가 응답입니다. */
            ServiceStoreResult runOnce( ServiceCommitAttempt& connection )
            {
                using Internal = SocialLogicInternal;
                ServiceRecord selfLink;
                ServiceRecord otherLink;
                ServiceRecord selfCount;
                ServiceRecord otherCount;
                const string  selfCountKey  = SocialCountKey{ _accountID }.str();
                const string  otherCountKey = SocialCountKey{ _otherID }.str();
                const bool    bReadOk       = Internal::readOrAbsent( connection, SocialLogic::getLinkTable(), SocialLinkKey{ _accountID, _otherID }.view(), selfLink ) &&
                                              Internal::readOrAbsent( connection, SocialLogic::getLinkTable(), SocialLinkKey{ _otherID, _accountID }.view(), otherLink ) &&
                                              Internal::readOrAbsent( connection, SocialLogic::getCountTable(), selfCountKey, selfCount ) &&
                                              Internal::readOrAbsent( connection, SocialLogic::getCountTable(), otherCountKey, otherCount );
                if ( bReadOk == false )
                    return ServiceStoreResult::Unavailable;

                SocialLinkState selfState  = SocialLinkState::None;
                SocialLinkState otherState = SocialLinkState::None;
                SocialCounts    selfCounts;
                SocialCounts    otherCounts;
                const bool      bDecoded = Internal::readLinkState( selfLink, selfState ) && Internal::readLinkState( otherLink, otherState ) && Internal::readCounts( selfCount, selfCounts ) &&
                                           Internal::readCounts( otherCount, otherCounts );
                if ( bDecoded == false )
                    return ServiceStoreResult::Corrupt; // 다시 읽어도 같다 — runAttempts 가 kUnavailable 로 돌려준다

                _decision = SocialCounts::decide( _policy, _operation, selfState, otherState, selfCounts, otherCounts );
                if ( _decision._bWrite == SW_FALSE )
                    return ServiceStoreResult::Ok;

                ServiceTransaction transaction;
                Internal::stageLink( transaction, _accountID, _otherID, selfLink, selfState, _decision._newSelfState, _now );
                Internal::stageLink( transaction, _otherID, _accountID, otherLink, otherState, _decision._newOtherState, _now );
                Internal::stageCounts( transaction, selfCountKey, selfCount, selfCounts, _decision._selfDelta );
                Internal::stageCounts( transaction, otherCountKey, otherCount, otherCounts, _decision._otherDelta );
                return connection.commit( transaction );
            }

        private:
            SocialLinkDecision       _decision;
            string                   _displayName;
            SocialLinkSettings       _policy; ///< 서비스 스레드에서 복사해 둔다. 저장소 스레드는 서비스를 읽지 않는다
            const IAccountNameIndex* _pNameIndex;
            AccountID                _accountID;
            AccountID                _otherID;
            UnixMilliseconds         _now;
            SocialLinkOperation      _operation;
        };

        /** @brief 한 계정의 관계를 읽습니다. 읽지 못한 줄이 하나라도 있으면 읽기 전체가 Corrupt 다(건너뛰면 그 줄의 막음이 빠진 목록이 된다). */
        struct SocialStoreJobs
        {
            /** @brief 관계를 모두 읽습니다. */
            static ServiceStoreRead<vector<SocialLink>> readLinks( IServiceStoreConnection& connection, AccountID accountID )
            {
                static_assert( SocialLimit::kMaxLinkPage <= OnlineLimit::kMaxListPage, "all social links of an account are read as one store page" );
                ServiceStoreRead<vector<SocialLink>> read;
                vector<ServiceRecord>                listRecord;
                const string                         prefix = SocialLinkKey::makePrefix( accountID );
                read._result                                = ServiceRecordReader::readPage( connection, SocialLogic::getLinkTable(), prefix, "", SocialLimit::kMaxLinkPage, SortOrder::Ascending, listRecord )._result;
                if ( read._result != ServiceStoreResult::Ok )
                    return read;
                for ( const ServiceRecord& record : listRecord )
                {
                    SocialLink link;
                    AccountID  ownerID = kInvalidAccountID;
                    const bool bParsed = SocialLinkKey::tryParse( record._key, ownerID, link._otherID ) && SocialLogicInternal::decodeLink( record, link._state, link._since );
                    if ( bParsed == false )
                    {
                        // 불러오기는 Unknown 으로 남고 update 가 `kLinkLoadRetry` 간격으로 다시 읽는다(applyLinksLoaded).
                        SocialLogicInternal::reportCorrupt( record );
                        read._value.clear();
                        read._result = ServiceStoreResult::Corrupt;
                        return read;
                    }
                    read._value.push_back( link );
                }
                return read;
            }

            /** @brief 상대 @p listOtherID 의 줄만 읽습니다. 없는 줄은 상태 None 으로 싣는다. */
            static ServiceStoreRead<vector<SocialLink>> readChangedLinks( IServiceStoreConnection& connection, AccountID accountID, const vector<AccountID>& listOtherID )
            {
                ServiceStoreRead<vector<SocialLink>> read;
                read._value.reserve( listOtherID.size() );
                for ( const AccountID otherID : listOtherID )
                {
                    ServiceRecord record;
                    if ( SocialLogicInternal::readOrAbsent( connection, SocialLogic::getLinkTable(), SocialLinkKey{ accountID, otherID }.view(), record ) == false )
                        return read; // 결과의 초기값이 Unavailable 이다
                    SocialLink link;
                    link._otherID = otherID;
                    if ( record._version != ServiceRecord::kAbsentVersion && SocialLogicInternal::decodeLink( record, link._state, link._since ) == false )
                    {
                        SocialLogicInternal::reportCorrupt( record );
                        read._result = ServiceStoreResult::Corrupt;
                        return read;
                    }
                    read._value.push_back( link );
                }
                read._result = ServiceStoreResult::Ok;
                return read;
            }
        };
    } // namespace

    SocialLogic::SocialLogic()
        : _mapAccountToLocal{}
        , _presenceRefreshQueue{}
        , _loadRetryQueue{}
        , _mapFriendToWatcher{}
        , _mapQuery{}
        , _completionBuffer{}
        , _notificationBuffer{}
        , _dependencies{}
        , _queryIDAllocator{}
        , _localIDAllocator{}
        , _store{}
    {
    }

    SocialLogic::~SocialLogic()
    {
        shutdown();
    }

    void SocialLogic::initialize( const Dependencies& dependencies )
    {
        SW_ASSERT( dependencies._pStore != nullptr );
        _dependencies = dependencies;
        _store.linkStore( dependencies._pStore );
        _replyOwner = dependencies._pRouter != nullptr ? dependencies._pRouter->createReplySubscription() : Subscription{};
    }

    void SocialLogic::shutdown()
    {
        _replyOwner.reset(); // 기다리던 접속 상태 답이 이 객체를 부르지 않게 지운다
        _mapQuery.clear();
        _mapAccountToLocal.clear();
        _presenceRefreshQueue.clear();
        _loadRetryQueue.clear();
        _mapFriendToWatcher.clear();
        _dependencies = Dependencies{};
        _store.linkStore( nullptr );
    }

    void SocialLogic::update( UnixMilliseconds now )
    {
        refreshPresence( now );
        retryFailedLoads( now );
        vector<SocialLinkChanged> listDeletedLink;
        _deletedLinkQueue.takeAll( listDeletedLink );
        // 탈퇴 정리가 지운 관계다. 관계를 바꾼 뒤(`applyLinkChange`)와 같이 이 서버의 상대를 다시 읽고 다른 서버에는 버스로 알린다
        for ( const SocialLinkChanged& changed : listDeletedLink )
        {
            reloadIfLocal( changed._secondID, changed._firstID );
            if ( _dependencies._pBus != nullptr )
                (void)SocialLogic::kLinksTopic.publish( *_dependencies._pBus, changed ); // 실패는 발행이 로그로 남겼다. 다른 서버의 상대는 다음 로그인에 다시 읽는다
        }
    }

    void SocialLogic::refreshPresence( UnixMilliseconds now )
    {
        vector<AccountID> listDue;
        _presenceRefreshQueue.takeDue( now, listDue, SocialLogicInternal::kPresenceRefreshBatch );
        for ( const AccountID accountID : listDue )
        {
            const auto localIt = _mapAccountToLocal.find( accountID );
            if ( localIt == _mapAccountToLocal.end() )
                continue; // 떠난 계정이다. 떠날 때 함께 빼지만(`removeAccount`) 어긋나도 없는 줄을 읽지 않는다
            _presenceRefreshQueue.set( accountID, now, SocialLogicInternal::kPresenceRefresh );
            if ( writePresenceRecord( SocialPresence{ localIt->second._activity, accountID, localIt->second._status } ) == false )
                SW_LOG_WARNING_ID( "SocialLogic.SocialLogicPresenceAccountNot", "SocialLogic: presence of account %# was not refreshed - it expires from the cache", accountID );
        }
    }

    void SocialLogic::retryFailedLoads( UnixMilliseconds now )
    {
        vector<AccountID> listDue;
        _loadRetryQueue.takeDue( now, listDue, SocialLogicInternal::kLinkLoadRetryBatch );
        for ( const AccountID accountID : listDue )
        {
            const auto localIt = _mapAccountToLocal.find( accountID );
            if ( localIt == _mapAccountToLocal.end() )
                continue; // 떠난 계정이다
            if ( localIt->second._loadingCount > 0 )
            {
                _loadRetryQueue.set( accountID, now, SocialLogicInternal::kLinkLoadRetry ); // 도는 읽기가 바뀐 줄만 읽는 것이면 성공해도 전체 읽기가 남는다. 전체 읽기가 성공하면 `applyLinksLoaded` 가 뺀다
                continue;
            }
            localIt->second._loadRetriedAt = now;
            startLoad( accountID, 0 );
        }
    }

    void SocialLogic::queueDeletedLinks( AccountID deletedID, const vector<AccountID>& listCounterpart ) const
    {
        if ( listCounterpart.empty() )
            return;
        vector<SocialLinkChanged> listDeletedLink;
        listDeletedLink.reserve( listCounterpart.size() );
        for ( const AccountID counterpartID : listCounterpart )
        {
            listDeletedLink.push_back( SocialLinkChanged{ deletedID, counterpartID } );
        }
        _deletedLinkQueue.pushRange( listDeletedLink ); // 한 탈퇴의 관계는 한 번에 쌓아 `update` 가 반쪽만 보지 않게 한다
    }

    ServiceStoreResult SocialLogic::deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds /*now*/, vector<AccountID>* pOutListCounterpart )
    {
        // 내 줄과 상대 쪽 짝 줄
        const ServiceStoreResult links = SocialLogicInternal::removeListedPairs<SocialLinkKey>( connection, SocialLogic::getLinkTable(), accountID, true, pOutListCounterpart );
        if ( links != ServiceStoreResult::Ok )
            return links;
        // 나를 막은 사람 — 내 쪽 줄이 없어 역색인으로 찾는다
        const ServiceStoreResult blockers =
            SocialLogicInternal::removeListedPairs<SocialBlockedByKey>( connection, SocialLogic::getBlockedByTable(), accountID, false, pOutListCounterpart );
        if ( blockers != ServiceStoreResult::Ok )
            return blockers;
        ServiceTransaction counts;
        counts.erase( SocialLogic::getCountTable(), SocialCountKey{ accountID }.view() );
        return ServiceCommitRunner::commitOnce( connection, counts );
    }

    void SocialLogic::changeLink( SocialLinkOperation operation, AccountID accountID, AccountID otherID, UnixMilliseconds now, uint64 requestTag )
    {
        if ( otherID == kInvalidAccountID || otherID == accountID )
        {
            pushCompletion( requestTag, SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
            return;
        }
        submitLinkJob( operation, accountID, otherID, string_view{}, now, requestTag );
    }

    void SocialLogic::requestFriendByName( AccountID accountID, string_view displayName, UnixMilliseconds now, uint64 requestTag )
    {
        if ( displayName.empty() )
        {
            pushCompletion( requestTag, SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
            return;
        }
        submitLinkJob( SocialLinkOperation::Request, accountID, kInvalidAccountID, displayName, now, requestTag );
    }

    void SocialLogic::submitLinkJob( SocialLinkOperation operation, AccountID accountID, AccountID otherID, string_view displayName, UnixMilliseconds now, uint64 requestTag )
    {
        (void)ensureLocal( accountID ); // 항목을 있게만 한다 — 쓰는 쪽은 저마다 다시 찾는다
        _store.submit( [policy = _dependencies._linkPolicy, pNameIndex = _dependencies._pNameIndex, operation, accountID, otherID, name = string( displayName ), now]( IServiceStoreConnection& connection )
        {
            SocialLinkStoreJobs runner{ policy, pNameIndex, operation, accountID, otherID, name, now };
            return runner.run( connection );
        }, [this, requestTag, accountID]( const SocialLinkResult& done )
        { applyLinkChange( requestTag, accountID, done._otherID, done._decision ); } );
    }

    void SocialLogic::applyLinkChange( uint64 requestTag, AccountID accountID, AccountID otherID, const SocialLinkDecision& decision )
    {
        SocialCompletion completion;
        completion._requestTag = requestTag;
        completion._otherID    = otherID;
        completion._result     = decision._result;
        _completionBuffer.push( std::move( completion ) );
        if ( decision._result != SocialResult::Ok || decision._bWrite == SW_FALSE )
            return;

        // 이 서버의 메모리는 두 사람 모두(접속해 있으면) 바뀐 줄을 다시 읽는다. 정한 값을 바로 넣지 않는 까닭: 두 커밋의 완료가 뒤바뀌어 오면 앞 커밋의 값이 남아 막음이 샌다.
        reloadIfLocal( accountID, otherID );
        reloadIfLocal( otherID, accountID );
        if ( _dependencies._pBus != nullptr )
            (void)SocialLogic::kLinksTopic.publish( *_dependencies._pBus, SocialLinkChanged{ accountID, otherID } ); // 실패는 발행이 로그로 남겼다. 다른 서버는 다음 로그인에 다시 읽는다

        if ( decision._bNotifyOtherRequested == SW_TRUE )
            _notificationBuffer.push( SocialNotification{ SocialPresence{}, otherID, accountID, 0, SocialNotificationType::FriendRequested } );
        if ( decision._bNotifyBothAdded == SW_TRUE )
        {
            _notificationBuffer.push( SocialNotification{ SocialPresence{}, otherID, accountID, 0, SocialNotificationType::FriendAdded } );
            _notificationBuffer.push( SocialNotification{ SocialPresence{}, accountID, otherID, 0, SocialNotificationType::FriendAdded } );
        }
        if ( decision._bNotifyOtherRemoved == SW_TRUE )
            _notificationBuffer.push( SocialNotification{ SocialPresence{}, otherID, accountID, 0, SocialNotificationType::FriendRemoved } );
    }

    void SocialLogic::listLinks( AccountID accountID, uint64 requestTag )
    {
        startLoad( accountID, requestTag ); // 목록은 항상 저장소에서 읽고, 메모리는 그 결과로 교체한다
    }

    SocialLogic::LocalAccount* SocialLogic::finishLoad( AccountID accountID, uint64 localID, bool bReadOk )
    {
        const auto localIt = _mapAccountToLocal.find( accountID );
        if ( localIt == _mapAccountToLocal.end() || localIt->second._localID != localID )
            return nullptr;
        LocalAccount& local = localIt->second;
        --local._loadingCount;
        if ( bReadOk == false )
            _loadRetryQueue.set( accountID, local._loadRetriedAt, SocialLogicInternal::kLinkLoadRetry ); // 첫 실패는 다음 틱에, 다시 읽기의 실패는 그 읽기를 건 때에서 간격 뒤에 다시 읽는다
        return &local;
    }

    void SocialLogic::applyChangedLinksLoaded( AccountID accountID, uint64 localID, bool bReadOk, const vector<SocialLink>& listLink )
    {
        LocalAccount* pLocal = finishLoad( accountID, localID, bReadOk );
        if ( pLocal == nullptr )
            return;
        if ( bReadOk )
        {
            for ( const SocialLink& link : listLink )
            {
                replaceLink( accountID, *pLocal, link );
            }
        }
        startChangedLoad( accountID, *pLocal );
    }

    void SocialLogic::applyLinksLoaded( AccountID accountID, uint64 localID, uint64 requestTag, bool bReadOk, vector<SocialLink>&& listLink )
    {
        LocalAccount* pLocal = finishLoad( accountID, localID, bReadOk );
        if ( pLocal != nullptr )
        {
            if ( bReadOk )
            {
                _loadRetryQueue.remove( accountID );
                replaceLinks( accountID, *pLocal, listLink );
                pLocal->_bLoaded = SW_TRUE;
            }
            startChangedLoad( accountID, *pLocal );
        }
        if ( requestTag == 0 )
            return; // 내부에서 건 읽기이다. 첫 요청이나 버스 알림에서 시작한 것이다
        SocialCompletion completion;
        completion._requestTag = requestTag;
        completion._result     = bReadOk ? SocialResult::Ok : SocialServiceResult::fail( OnlineError::kUnavailable );
        completion._listLink   = std::move( listLink );
        _completionBuffer.push( std::move( completion ) );
    }

    AccountBlockState SocialLogic::queryBlockLocal( AccountID ownerID, AccountID otherID ) const
    {
        const auto localIt = _mapAccountToLocal.find( ownerID );
        if ( localIt == _mapAccountToLocal.end() || localIt->second._bLoaded == SW_FALSE )
            return AccountBlockState::Unknown; // 읽기 전에는 막음이 있는지 모른다 — 막지 않음으로 답하면 로그인 직후에 막은 사람의 말이 샌다
        const SocialLink* pLink = VectorUtil::findBy<&SocialLink::_otherID>( localIt->second._listLink, otherID );
        return pLink != nullptr ? SocialCounts::toBlockState( pLink->_state ) : AccountBlockState::NotBlocked;
    }

    void SocialLogic::attachAccount( AccountID accountID )
    {
        (void)ensureLocal( accountID ); // 로그인 때 관계 읽기를 건다 — 친구 기능을 부르기 전에도 차단을 지킨다
    }

    void SocialLogic::setPresence( AccountID accountID, SocialPresenceStatus status, string_view activity, UnixMilliseconds now, uint64 requestTag )
    {
        const bool bValid = status != SocialPresenceStatus::Offline && status < SocialPresenceStatus::Count &&
                            activity.size() <= static_cast<size_t>( SocialLimit::kMaxActivitySize );
        if ( bValid == false )
        {
            pushCompletion( requestTag, SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
            return;
        }
        if ( writePresenceRecord( SocialPresence{ string( activity ), accountID, status } ) == false )
        {
            pushCompletion( requestTag, SocialServiceResult::fail( OnlineError::kInvalidRequest ) ); // 캐시 값을 못 쓰면 이 서버의 상태도 바꾸지 않는다
            return;
        }
        LocalAccount& local = ensureLocal( accountID );
        local._status       = status;
        local._activity     = string( activity );
        _presenceRefreshQueue.set( accountID, now, SocialLogicInternal::kPresenceRefresh );
        publishPresence( accountID, local );
        pushCompletion( requestTag, SocialResult::Ok );
    }

    void SocialLogic::queryFriendPresence( AccountID accountID, uint64 requestTag )
    {
        const LocalAccount& local   = ensureLocal( accountID );
        const uint64        queryID = _queryIDAllocator.allocate();
        PresenceQuery       query;
        query._requestTag = requestTag;
        vector<AccountID> listCachedFriend;
        for ( const SocialLink& link : local._listLink )
        {
            if ( link._state != SocialLinkState::Friend )
                continue;
            const auto friendIt = _mapAccountToLocal.find( link._otherID );
            if ( friendIt != _mapAccountToLocal.end() && friendIt->second._status != SocialPresenceStatus::Offline )
            {
                query._listPresence.push_back( SocialPresence{ friendIt->second._activity, link._otherID, friendIt->second._status } ); // 이 서버의 계정이므로 캐시를 읽지 않는다
                continue;
            }
            if ( _dependencies._pRouter == nullptr )
            {
                query._listPresence.push_back( SocialPresence{ string{}, link._otherID, SocialPresenceStatus::Offline } );
                continue;
            }
            listCachedFriend.push_back( link._otherID );
        }
        if ( listCachedFriend.empty() == false )
        {
            query._outstandingCount = static_cast<int32>( listCachedFriend.size() ); // 먼저 다 세고 표에 올려 둔다 — 맡기지 못한 요청은 그 자리에서 끝난다
            _mapQuery[queryID]      = std::move( query );
            for ( const AccountID friendID : listCachedFriend )
            {
                _dependencies._pRouter->submit( CacheRequest::makeGet( SocialPresenceKey{ friendID }.view() ), _replyOwner, [this, queryID, friendID]( const CacheReply& reply )
                { onPresenceReply( queryID, friendID, reply ); } );
            }
            return;
        }
        SocialCompletion completion;
        completion._requestTag   = requestTag;
        completion._listPresence = std::move( query._listPresence );
        _completionBuffer.push( std::move( completion ) );
    }

    void SocialLogic::removeAccount( AccountID accountID )
    {
        const auto localIt = _mapAccountToLocal.find( accountID );
        if ( localIt == _mapAccountToLocal.end() )
            return;
        if ( localIt->second._status != SocialPresenceStatus::Offline )
        {
            localIt->second._status = SocialPresenceStatus::Offline;
            localIt->second._activity.clear();
            publishPresence( accountID, localIt->second );
            if ( _dependencies._pRouter != nullptr )
                _dependencies._pRouter->submit( CacheRequest::makeErase( SocialPresenceKey{ accountID }.view() ) );
        }
        replaceLinks( accountID, localIt->second, {} );
        _presenceRefreshQueue.remove( accountID );
        _loadRetryQueue.remove( accountID );
        _mapAccountToLocal.erase( localIt );
    }

    void SocialLogic::handleBusMessage( const ServerBus& bus, const ServerBusMessage& message )
    {
        SocialLinkChanged changed;
        if ( SocialLogic::kLinksTopic.read( bus, message, changed ) == ServerBusReadResult::Read )
        {
            reloadIfLocal( changed._firstID, changed._secondID );
            reloadIfLocal( changed._secondID, changed._firstID );
            return;
        }
        SocialPresence presence;
        if ( SocialLogic::kPresenceTopic.read( bus, message, presence ) == ServerBusReadResult::Read )
            notifyFriendsOfPresence( presence );
    }

    SocialLogic::LocalAccount& SocialLogic::ensureLocal( AccountID accountID )
    {
        LocalAccount& local = _mapAccountToLocal[accountID];
        if ( local._bLoaded == SW_FALSE && local._loadingCount == 0 )
            startLoad( accountID, 0 );
        return local;
    }

    void SocialLogic::startLoad( AccountID accountID, uint64 requestTag )
    {
        LocalAccount& local = _mapAccountToLocal[accountID];
        if ( local._localID == 0 )
            local._localID = _localIDAllocator.allocate(); // 새 항목은 늘 이 읽기로 시작한다
        ++local._loadingCount;
        _store.submit( [accountID]( IServiceStoreConnection& connection )
        { return SocialStoreJobs::readLinks( connection, accountID ); },
                       [this, accountID, localID = local._localID, requestTag]( ServiceStoreRead<vector<SocialLink>>& read )
        { applyLinksLoaded( accountID, localID, requestTag, read.isOk(), std::move( read._value ) ); } );
    }

    void SocialLogic::reloadIfLocal( AccountID accountID, AccountID otherID )
    {
        const auto localIt = _mapAccountToLocal.find( accountID );
        if ( localIt == _mapAccountToLocal.end() )
            return;
        VectorUtil::addUnique( localIt->second._listChangedID, otherID );
        startChangedLoad( accountID, localIt->second );
    }

    void SocialLogic::startChangedLoad( AccountID accountID, LocalAccount& local )
    {
        if ( local._loadingCount > 0 || local._listChangedID.empty() )
            return; // 도는 읽기는 바뀌기 전 값일 수 있다 - 끝난 뒤에 읽어야 옛 값이 새 값을 덮지 않는다
        vector<AccountID> listOtherID = std::move( local._listChangedID );
        local._listChangedID.clear();
        if ( local._bLoaded == SW_FALSE )
        {
            startLoad( accountID, 0 );
            return;
        }
        ++local._loadingCount;
        _store.submit( [accountID, listOtherID = std::move( listOtherID )]( IServiceStoreConnection& connection )
        { return SocialStoreJobs::readChangedLinks( connection, accountID, listOtherID ); },
                       [this, accountID, localID = local._localID]( const ServiceStoreRead<vector<SocialLink>>& read )
        { applyChangedLinksLoaded( accountID, localID, read.isOk(), read._value ); } );
    }

    void SocialLogic::replaceLinks( AccountID accountID, LocalAccount& local, const vector<SocialLink>& listLink )
    {
        for ( const SocialLink& link : local._listLink )
        {
            removeFriendWatcher( accountID, link );
        }
        local._listLink = listLink;
        for ( const SocialLink& link : local._listLink )
        {
            addFriendWatcher( accountID, link );
        }
    }

    void SocialLogic::replaceLink( AccountID accountID, LocalAccount& local, const SocialLink& link )
    {
        const auto linkIt = VectorUtil::lowerBoundBy<&SocialLink::_otherID>( local._listLink, link._otherID ); // 저장소 키(고정 폭 16 진수) 순서라 상대 id 순서다
        const bool bFound = linkIt != local._listLink.end() && linkIt->_otherID == link._otherID;
        if ( bFound )
            removeFriendWatcher( accountID, *linkIt );
        addFriendWatcher( accountID, link );
        if ( link._state == SocialLinkState::None )
        {
            if ( bFound )
                local._listLink.erase( linkIt );
        }
        else if ( bFound )
        {
            *linkIt = link;
        }
        else
        {
            local._listLink.insert( linkIt, link );
        }
    }

    void SocialLogic::addFriendWatcher( AccountID accountID, const SocialLink& link )
    {
        if ( link._state == SocialLinkState::Friend )
            (void)_mapFriendToWatcher[link._otherID].insert( accountID ); // 저장소 키가 `<나>/<상대>` 라 한 목록에 같은 상대가 두 번 오지 않는다
    }

    void SocialLogic::removeFriendWatcher( AccountID accountID, const SocialLink& link )
    {
        if ( link._state != SocialLinkState::Friend )
            return;
        const auto watchersIt = _mapFriendToWatcher.find( link._otherID );
        if ( watchersIt == _mapFriendToWatcher.end() ) // addFriendWatcher 가 넣은 것만 뺀다 — 없으면 역색인이 관계 목록과 갈라진 것이다
            FatalFormat::reportFatalError( "SocialLogic: friend index has no watchers of account %# while account %# lists it", link._otherID, accountID );
        unordered_set<AccountID>& uniqueWatcher = watchersIt->second;
        if ( uniqueWatcher.erase( accountID ) == 0 )
            FatalFormat::reportFatalError( "SocialLogic: friend index lost watcher %# of account %#", accountID, link._otherID );
        if ( uniqueWatcher.empty() )
            _mapFriendToWatcher.erase( watchersIt );
    }

    bool SocialLogic::writePresenceRecord( const SocialPresence& presence ) const
    {
        CacheValue value;
        if ( CacheRecordTable<SocialPresence>{}.tryMakeValue( presence, value ) == false )
            return false;
        if ( _dependencies._pRouter == nullptr )
            return true;
        _dependencies._pRouter->submit( CacheRequest::makeSet( SocialPresenceKey{ presence._accountID }.view(), std::move( value ),
                                                               SocialLogicInternal::kPresenceTTL ) );
        return true;
    }

    void SocialLogic::publishPresence( AccountID accountID, const LocalAccount& local )
    {
        const SocialPresence presence{ local._activity, accountID, local._status };
        notifyFriendsOfPresence( presence ); // 이 서버의 계정이다
        if ( _dependencies._pBus == nullptr )
            return;
        (void)SocialLogic::kPresenceTopic.publish( *_dependencies._pBus, presence ); // 실패는 발행이 로그로 남겼다
    }

    void SocialLogic::notifyFriendsOfPresence( const SocialPresence& presence )
    {
        const auto watchersIt = _mapFriendToWatcher.find( presence._accountID ); // 서버 전 계정을 훑지 않고 이 계정을 친구로 둔 계정만 본다
        if ( watchersIt == _mapFriendToWatcher.end() )
            return;
        for ( const AccountID watcherID : watchersIt->second )
        {
            _notificationBuffer.push( SocialNotification{ presence, watcherID, presence._accountID, 0, SocialNotificationType::PresenceChanged } );
        }
    }

    void SocialLogic::onPresenceReply( uint64 queryID, AccountID friendID, const CacheReply& reply )
    {
        const auto queryIt = _mapQuery.find( queryID );
        if ( queryIt == _mapQuery.end() )
            return;
        PresenceQuery& query = queryIt->second;
        SocialPresence presence{ string{}, friendID, SocialPresenceStatus::Offline };
        const bool     bUnusable = reply._result == ServiceStoreResult::Ok && ( CacheRecordTable<SocialPresence>{}.decode( reply, presence ) == false || presence._accountID != friendID );
        if ( bUnusable )
            presence = SocialPresence{ string{}, friendID, SocialPresenceStatus::Offline };
        query._listPresence.push_back( std::move( presence ) );
        if ( --query._outstandingCount > 0 )
            return;
        SocialCompletion completion;
        completion._requestTag   = query._requestTag;
        completion._listPresence = std::move( query._listPresence );
        _completionBuffer.push( std::move( completion ) );
        _mapQuery.erase( queryIt );
    }

    void SocialLogic::pushCompletion( uint64 requestTag, SocialServiceResult result )
    {
        SocialCompletion completion;
        completion._requestTag = requestTag;
        completion._result     = result;
        _completionBuffer.push( std::move( completion ) );
    }

    const ServiceRecordTable<SocialLinkStoreRecord>& SocialLogic::getLinkTable()
    {
        static const ServiceRecordTable<SocialLinkStoreRecord> s_table{ "social_link" };
        return s_table;
    }

    const ServiceRecordTable<SocialCounts>& SocialLogic::getCountTable()
    {
        static const ServiceRecordTable<SocialCounts> s_table{ "social_count" };
        return s_table;
    }

    const ServiceIndexTable& SocialLogic::getBlockedByTable()
    {
        static const ServiceIndexTable s_table{ "social_blocked_by" };
        return s_table;
    }

    AccountContact SocialLogic::readContact( IServiceStoreConnection& connection, AccountID fromID, AccountID toID )
    {
        const AccountBlockState selfState = SocialLogicInternal::readBlockState( connection, fromID, toID );
        if ( selfState != AccountBlockState::NotBlocked )
            return AccountContact{ fromID, toID, selfState, AccountBlockState::Unknown }; // 답이 정해졌다. 상대 줄을 읽지 않는다
        return AccountContact{ fromID, toID, selfState, SocialLogicInternal::readBlockState( connection, toID, fromID ) };
    }
} // namespace sw
