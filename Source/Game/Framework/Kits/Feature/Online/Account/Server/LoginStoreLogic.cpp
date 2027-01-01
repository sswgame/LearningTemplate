#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginStoreLogic.h"

#include "Core/Base/CharUtil.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginSecretVault.h"
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionListener.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    /** @brief 이름 · 비밀번호 계정(`login_account`, 키는 소문자 이름)입니다. */
    REFLECT()
    struct LoginAccountRecord
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _accountID{ 0 };
        PROPERTY( MaxCount = LoginConstant::kMaxLoginNameSize )
        string _displayName{};
        PROPERTY( Min = 0, Max = 255 )
        uint8 _arrSalt[LoginConstant::kSaltSize]{};
        PROPERTY()
        Secret32 _passwordHash{};
        PROPERTY()
        uint32 _hashMemoryKiB{ 0 }; ///< 해시 매개변수(`NetPasswordHashParams`) — 값을 바꾸면 다음 로그인이 다시 해시한다
        PROPERTY()
        uint32 _hashIterationCount{ 0 };
        PROPERTY()
        uint32 _hashParallelism{ 0 };

        ServiceRecordUnknownFields _unknownProperties{};

        NetPasswordHashParams getHashParams() const
        {
            NetPasswordHashParams params;
            params._memoryKiB      = _hashMemoryKiB;
            params._iterationCount = _hashIterationCount;
            params._parallelism    = _hashParallelism;
            return params;
        }
        /** @brief 저장된 해시의 입력(매개변수와 솔트)입니다. */
        PasswordHashParams getHashInput() const
        {
            PasswordHashParams input;
            input._params = getHashParams();
            Memory::copy( input._arrSalt, _arrSalt, LoginConstant::kSaltSize );
            return input;
        }
        /** @brief 새로 계산한 해시의 입력(매개변수와 솔트)과 해시 값을 함께 적습니다(둘이 어긋난 레코드를 만들지 못하게 한 함수로 묶는다). */
        void setPasswordHash( const PasswordHashParams& input, const uint8 ( &arrHash )[LoginConstant::kPasswordHashSize] )
        {
            _hashMemoryKiB      = input._params._memoryKiB;
            _hashIterationCount = input._params._iterationCount;
            _hashParallelism    = input._params._parallelism;
            Memory::copy( _arrSalt, input._arrSalt, LoginConstant::kSaltSize );
            Memory::copy( _passwordHash.reveal(), arrHash, LoginConstant::kPasswordHashSize );
        }
    };

    /** @brief 계정 프로필(`login_account_id`, 키는 계정 16 진)입니다. 이름, 게스트, 외부 계정을 가리지 않고 모든 계정에 하나씩 있습니다. */
    REFLECT()
    struct LoginProfileRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kMaxLoginNameSize )
        string _nameKey{}; ///< 이름과 비밀번호가 있으면 소문자 이름 키이고, 아니면 빈 문자열이다
        PROPERTY( MaxCount = LoginConstant::kMaxDisplayNameSize )
        string _displayName{};
        PROPERTY( MaxCount = LoginConstant::kDigestHexSize )
        string _guestDigestHex{}; ///< 게스트 장치 다이제스트이다. 지울 때 그 레코드를 찾는 데 쓰며, 없으면 빈 문자열이다
        PROPERTY( Name = "deletionDueMs" )
        UnixMilliseconds _deletionDue{};
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bGuest{ SW_FALSE };

        ServiceRecordUnknownFields _unknownProperties{};
        uint64                     _version{ 0 }; ///< 읽은 레코드 버전(저장하지 않는다)
    };

    /** @brief 세션(`login_session`, 키는 세션 16 진)입니다. 토큰 비밀은 담지 않고 그 다이제스트만 담는다. */
    REFLECT()
    struct LoginSessionRecord
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _accountID{ 0 };
        PROPERTY( Name = "issuedAtMs" )
        UnixMilliseconds _issuedAt{};
        PROPERTY( Name = "expiresAtMs" )
        UnixMilliseconds _expiresAt{};
        PROPERTY( Name = "resumeDeadlineMs" )
        UnixMilliseconds _resumeDeadline{}; ///< 기준점(0)이면 접속해 있다
        PROPERTY()
        uint32 _rotation{ 0 };
        PROPERTY()
        Secret32 _tokenDigest{};
        PROPERTY()
        LoginRevokeReason _revokeReason{ LoginRevokeReason::None }; ///< None 이 아니면 묘비이다

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 계정 → 외부 주체 연결(`login_account_external`, 키 `<계정 16 진>/<제공자>`)입니다. */
    REFLECT()
    struct LoginExternalSubjectRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kDigestHexSize )
        string _subjectDigestHex{};

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 신원(기기 비밀 · 제공자 주체)에서 계정을 찾거나 만들어 세션을 여는 로그인(`guestLogin` · `platformLogin`)의 입력입니다. 글은 호출자가 빌려 준다. */
    struct LoginStoreLogic::IdentityLogin
    {
        bool                   _bGuest{ false };
        string_view            _key{};                  ///< 신원 → 계정 표(게스트면 `account_guest`, 아니면 `login_external`)의 키
        string_view            _digestHex{};            ///< 장치 비밀 · 외부 주체의 다이제스트(16진)
        string_view            _provider{};             ///< 플랫폼만
        string_view            _displayNameHint{};      ///< 플랫폼만
        const LoginLinkSecret* _pLinkSecret{ nullptr }; ///< 플랫폼만
    };

    namespace
    {
        /** @brief 외부 주체 → 계정(`login_external`) 키 `<제공자>/<주체 다이제스트 16진>` 입니다. */
        constexpr utf8 kLoginExternalKeyLayout[] = "%s/%s";
        /** @brief 계정 → 외부 주체(`login_account_external`) 키 `<계정 16진>/<제공자>` 입니다. 계정의 연동을 `<계정 16진>/` 로 열거한다. */
        constexpr utf8 kLoginAccountExternalKeyLayout[] = "%x/%s";
        /** @brief 연동 비밀(`login_account_secret`) 키 `<계정 16진>/<제공자>` 입니다. 연동 줄과 같은 모양이다. */
        constexpr utf8 kLoginAccountSecretKeyLayout[] = "%x/%s";
        /** @brief 철회 대기열(`login_revoke_queue`) 키 `<제공자>/<계정 16진>` 입니다. */
        constexpr utf8 kLoginRevokeKeyLayout[] = "%s/%x";
        /** @brief 탈퇴 예약(`account_deletion`) 키 `<예정 시각 16진>/<계정 16진>` 입니다. 키 순서가 예정 순서다. */
        constexpr utf8 kLoginDeletionKeyLayout[] = "%t/%x";
        /** @brief 계정 단위 표(`login_account_id` · `login_account_session` · 탈퇴 뒤 대기열) 키 `<계정 16진>` 입니다. */
        constexpr utf8 kLoginAccountKeyLayout[] = "%x";
        /** @brief 세션(`login_session`) 키 `<세션 16진>` 입니다. 세션 TTL 색인 줄의 끝 칸이기도 하다. */
        constexpr utf8 kLoginSessionKeyLayout[] = "%x";
        using LoginAccountKey                   = ServiceKey<kLoginAccountKeyLayout>;
        using LoginSessionKey                   = ServiceKey<kLoginSessionKeyLayout>;
        using LoginExternalKey                  = ServiceKey<kLoginExternalKeyLayout>;
        using LoginAccountExternalKey           = ServiceKey<kLoginAccountExternalKeyLayout>;
        using LoginAccountSecretKey             = ServiceKey<kLoginAccountSecretKeyLayout>;
        using LoginRevokeKey                    = ServiceKey<kLoginRevokeKeyLayout>;
        using LoginDeletionKey                  = ServiceKey<kLoginDeletionKeyLayout>;

        struct LoginStoreLogicInternal
        {
            static constexpr int32 kMaxLinkCount       = 16;
            static constexpr utf8  kDigestLabel[]      = "sw-login-token-digest-v1";
            static constexpr utf8  kGuestLabel[]       = "sw-guest-v1";
            static constexpr utf8  kSubjectLabel[]     = "sw-platform-subject-v1:";
            static constexpr utf8  kGuestNamePrefix[]  = "Guest-";
            static constexpr utf8  kPlayerNamePrefix[] = "Player";
            static constexpr int32 kMaxHintNameSize    = 12;

            static const ServiceRecordTable<LoginAccountRecord>& getAccountTable()
            {
                static const ServiceRecordTable<LoginAccountRecord> s_table{ "login_account" };
                return s_table;
            }

            static const ServiceRecordTable<LoginProfileRecord>& getAccountIDTable()
            {
                static const ServiceRecordTable<LoginProfileRecord> s_table{ "login_account_id" };
                return s_table;
            }

            static const ServiceRecordTable<LoginSessionRecord>& getSessionTable()
            {
                static const ServiceRecordTable<LoginSessionRecord> s_table{ "login_session" };
                return s_table;
            }

            static const ServiceIndexTable& getSessionExpiryTable()
            {
                static const ServiceIndexTable s_table{ "login_session_expiry" };
                return s_table;
            }

            static const ServiceLinkTable& getAccountSessionTable()
            {
                static const ServiceLinkTable s_table{ "login_account_session" };
                return s_table;
            }

            static const ServiceLinkTable& getGuestTable()
            {
                static const ServiceLinkTable s_table{ "account_guest" };
                return s_table;
            }

            static const ServiceLinkTable& getExternalTable()
            {
                static const ServiceLinkTable s_table{ "login_external" };
                return s_table;
            }

            static const ServiceRecordTable<LoginExternalSubjectRecord>& getAccountExternalTable()
            {
                static const ServiceRecordTable<LoginExternalSubjectRecord> s_table{ "login_account_external" };
                return s_table;
            }

            static const ServiceIndexTable& getDeletionListenerTable()
            {
                static const ServiceIndexTable s_table{ "account_after_delete" };
                return s_table;
            }

            /** @brief 판이 오른 탈퇴 훅의 다시 돌기 진행입니다. 키는 키트 이름이다. */
            static const ServiceRecordTable<ServiceBackfillRecord>& getDeletionReplayTable()
            {
                static const ServiceRecordTable<ServiceBackfillRecord> s_table{ "account_after_delete_replay" };
                return s_table;
            }

            /** @brief 계정 키트의 백필 진행 표입니다(`ServiceBackfillRecord`). 키는 백필 이름이다. */
            static const ServiceRecordTable<ServiceBackfillRecord>& getBackfillTable()
            {
                static const ServiceRecordTable<ServiceBackfillRecord> s_table{ "account_backfill" };
                return s_table;
            }

            static constexpr const utf8* kDeleteAction             = "account.delete"; ///< 탈퇴 정리가 계정을 지우며 남기는 감사 줄의 동작 코드다. 묘비 백필이 이 줄로 옛 탈퇴 계정을 찾는다
            static constexpr const utf8* kTombstoneBackfillKey     = "tombstone";
            static constexpr uint32      kTombstoneBackfillVersion = 0; ///< 탈퇴 줄을 읽는 규칙을 바꾸면 올려 다시 훑는다

            static const ServiceIndexTable& getDeletionTable()
            {
                static const ServiceIndexTable s_table{ "account_deletion" };
                return s_table;
            }

            static const ServiceOpaqueTable& getAccountSecretTable()
            {
                static const ServiceOpaqueTable s_table{ "login_account_secret" };
                return s_table;
            }

            static const ServiceOpaqueTable& getRevokeTable()
            {
                static const ServiceOpaqueTable s_table{ "login_revoke_queue" };
                return s_table;
            }

            using AccountRecord = LoginAccountRecord;
            using ProfileRecord = LoginProfileRecord;
            using SessionRecord = LoginSessionRecord;

            /** @brief 세션을 지금 쓸 수 있는지 판정합니다. 쓸 수 없으면 그 이유를 결과로 반환합니다. */
            static LoginServiceResult evaluateSession( const SessionRecord& session, UnixMilliseconds now )
            {
                if ( session._revokeReason != LoginRevokeReason::None )
                    return LoginResult::Revoked;
                if ( now >= session._expiresAt )
                    return LoginResult::Expired;
                if ( session._resumeDeadline != UnixMilliseconds{} && now >= session._resumeDeadline )
                    return LoginResult::Expired;
                return LoginResult::Ok;
            }

            [[nodiscard]] static bool decodeAccount( const ServiceRecord& raw, AccountRecord& outRecord ) { return getAccountTable().decode( raw, outRecord ); }

            [[nodiscard]] static bool decodeProfile( const ServiceRecord& raw, uint64 version, ProfileRecord& outRecord )
            {
                ProfileRecord record;
                if ( getAccountIDTable().decode( raw, record ) == false )
                    return false;
                record._version = version;
                outRecord       = std::move( record );
                return true;
            }

            [[nodiscard]] static bool decodeSession( const ServiceRecord& raw, SessionRecord& outRecord ) { return getSessionTable().decode( raw, outRecord ); }

            /** @brief 계정 → 외부 주체 연결의 주체 다이제스트를 읽습니다. 깨졌으면(표가 오류 로그를 남긴다) false 입니다. */
            [[nodiscard]] static bool decodeSubjectDigest( const ServiceRecord& raw, string& outDigestHex )
            {
                LoginExternalSubjectRecord record;
                if ( getAccountExternalTable().decode( raw, record ) == false )
                    return false;
                outDigestHex = std::move( record._subjectDigestHex );
                return true;
            }

            /**
             * @brief 세션 레코드를 쓰고 그 만료 시각의 TTL 색인 줄을 함께 넣습니다. 세션을 쓰는 모든 곳이 이 함수를 지난다 — 만료를 늦춘 세션은 새 줄이 맡는다.
             * @details 밀려난 세션(묘비) · 끝난 세션은 로그아웃하지 않으면 지우는 길이 없어 로그인마다 쌓였다. 줄은 만료 뒤 TTL 규칙(`makeSessionTTLRule`)이 지운다.
             */
            static void stageSession( ServiceTransaction& inoutTransaction, string_view sessionKey, const SessionRecord& session, uint64 expectedVersion )
            {
                inoutTransaction.put( getSessionTable(), sessionKey, session, expectedVersion );
                inoutTransaction.put( getSessionExpiryTable(), ServiceTTLRule::makeTTLIndexKey( session._expiresAt, sessionKey ), ServiceRecord::kAnyVersion );
            }

            /** @brief 세션 @p inoutSession 을 까닭 @p reason 의 끊긴 표지(묘비)로 남깁니다. 표지는 @p tombstoneEnd 를 넘겨 살지 않습니다. */
            static void stageRevokedSession( ServiceTransaction& inoutTransaction, string_view sessionKey, SessionRecord& inoutSession, LoginRevokeReason reason,
                                             UnixMilliseconds tombstoneEnd, uint64 expectedVersion )
            {
                inoutSession._revokeReason = reason;
                inoutSession._expiresAt    = MathUtil::min( inoutSession._expiresAt, tombstoneEnd );
                stageSession( inoutTransaction, sessionKey, inoutSession, expectedVersion );
            }

            /** @brief 세션 레코드의 만료 시각을 읽습니다(TTL 쓸기). 읽지 못하면 지우지 않는다. */
            [[nodiscard]] static bool readSessionExpiryMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                SessionRecord session;
                if ( decodeSession( record, session ) == false )
                    return false;
                outTime = session._expiresAt;
                return true;
            }

            static bool isValidPassword( string_view password )
            {
                const int32 size = static_cast<int32>( password.size() );
                return LoginConstant::kMinPasswordSize <= size && size <= LoginConstant::kMaxPasswordSize;
            }

            [[nodiscard]] static bool tryComputeTokenDigest( ILoginCrypto& crypto, const uint8 ( &arrSecret )[LoginConstant::kTokenSecretSize],
                                                             uint8 ( &outDigest )[LoginConstant::kDigestSize] )
            {
                return crypto.tryComputeKeyedHash( arrSecret, LoginConstant::kTokenSecretSize, reinterpret_cast<const uint8*>( kDigestLabel ),
                                                   static_cast<int32>( sizeof( kDigestLabel ) - 1 ), outDigest, LoginConstant::kDigestSize );
            }

            [[nodiscard]] static bool tryComputeGuestDigestHex( ILoginCrypto& crypto, const uint8 ( &arrDeviceSecret )[LoginConstant::kDeviceSecretSize], string& outHex )
            {
                uint8 arrDigest[LoginConstant::kDigestSize];
                if ( crypto.tryComputeKeyedHash( arrDeviceSecret, LoginConstant::kDeviceSecretSize, reinterpret_cast<const uint8*>( kGuestLabel ),
                                                 static_cast<int32>( sizeof( kGuestLabel ) - 1 ), arrDigest, LoginConstant::kDigestSize ) == false )
                    return false;
                outHex = HexUtil::encodeBytes( arrDigest, static_cast<size_t>( LoginConstant::kDigestSize ) );
                return true;
            }

            /** @brief 외부 주체의 다이제스트를 계산합니다. 키는 주체 문자열이고 정보는 라벨 뒤에 제공자 이름을 붙인 것이므로, 제공자가 다르면 같은 주체 문자열도 다른 다이제스트가 나옵니다. */
            [[nodiscard]] static bool tryComputeSubjectDigestHex( ILoginCrypto& crypto, string_view provider, string_view subject, string& outHex )
            {
                StringBuilder<constant::buffer::kMax128> info;
                info.appendFormat( "%#%#", kSubjectLabel, provider );
                uint8 arrDigest[LoginConstant::kDigestSize];
                if ( crypto.tryComputeKeyedHash( reinterpret_cast<const uint8*>( subject.data() ), static_cast<int32>( subject.size() ), reinterpret_cast<const uint8*>( info.c_str() ),
                                                 static_cast<int32>( info.size() ), arrDigest, LoginConstant::kDigestSize ) == false )
                    return false;
                outHex = HexUtil::encodeBytes( arrDigest, static_cast<size_t>( LoginConstant::kDigestSize ) );
                return true;
            }

            /** @brief 제공자 이름과 주체 글이 연동 입력으로 쓸 수 있는 꼴인지 봅니다. */
            [[nodiscard]] static bool isValidExternalInput( string_view provider, string_view subject )
            {
                return StringUtil::isTokenText( provider, LoginConstant::kMaxProviderNameSize, "_" ) && subject.empty() == false;
            }

            /** @brief 외부 주체의 연동 키와 그 키에 든 다이제스트입니다. */
            struct ExternalIdentityKey
            {
                LoginExternalKey _key;
                string           _digestHex;
            };

            /** @brief 외부 주체의 다이제스트와 연동 키를 만듭니다(외부 로그인 · 연동이 같이 쓴다). 입력 검사(`isValidExternalInput`)는 부르는 쪽이 먼저 합니다. 실패 값은 `OnlineError` 입니다. */
            [[nodiscard]] static expected<ExternalIdentityKey, uint16> makeExternalKey( ILoginCrypto& crypto, string_view provider, string_view subject )
            {
                string digestHex;
                if ( tryComputeSubjectDigestHex( crypto, provider, subject, digestHex ) == false )
                    return unexpected( OnlineError::kUnavailable );
                optional<LoginExternalKey> key = LoginExternalKey::tryMake( provider, digestHex );
                if ( key.has_value() == false )
                    return unexpected( OnlineError::kInvalidRequest );
                return ExternalIdentityKey{ std::move( *key ), std::move( digestHex ) };
            }

            /** @brief 저장된 연동 레코드에서 외부 주체 키를 되살립니다(연동 해제 · 탈퇴가 같이 쓴다). 레코드가 깨졌으면 false 입니다. */
            [[nodiscard]] static bool tryReadStoredExternalKey( const ServiceRecord& link, string_view provider, optional<LoginExternalKey>& outKey )
            {
                string digestHex;
                if ( decodeSubjectDigest( link, digestHex ) == false )
                    return false;
                outKey = LoginExternalKey::tryMake( provider, digestHex );
                return outKey.has_value();
            }

            /**
             * @brief 외부 로그인이 준 연동 비밀을 봉인해 계정 옆 칸에 씁니다. 비밀이 없으면 아무것도 붙이지 않습니다(같은 제공자로 다시 로그인하면 덮어쓴다).
             * @details 봉인의 문맥은 줄의 키(`<계정>/<제공자>`)다. 제공자만 묶으면 한 계정의 봉인을 다른 계정의 줄에 옮겨 그 계정의 탈퇴가 남의 토큰을 철회하게 할 수 있다.
             */
            static void stageLinkSecret( ServiceTransaction& inoutTransaction, uint64 accountID, string_view provider, const LoginLinkSecret* pLinkSecret )
            {
                const bool bHasSecret = pLinkSecret != nullptr && pLinkSecret->_pVault != nullptr && pLinkSecret->_secret.empty() == false;
                if ( bHasSecret == false )
                    return;
                const LoginAccountSecretKey key{ accountID, provider };
                vector<uint8>               listSealed;
                if ( pLinkSecret->_pVault->seal( pLinkSecret->_secret.reveal(), key.view(), listSealed ) == false )
                {
                    SW_LOG_ERROR_ID( "LoginStoreLogic.LinkSecretNotSealed", "제공자 '%#' 의 연동 비밀을 암호화하지 못해 저장하지 않습니다 - 로그인은 이어지고 탈퇴 때 철회하지 못합니다", string( provider ).c_str() );
                    return;
                }
                inoutTransaction.put( getAccountSecretTable(), key.view(), SecretBytes( listSealed.data(), listSealed.size() ) );
            }

            /** @brief 계정의 연동 비밀이 있으면 칸에서 지우고 철회 대기열로 옮기는 쓰기를 붙입니다(탈퇴 · 연동 해제). 비밀이 없으면 아무것도 붙이지 않습니다. */
            static ServiceStoreResult stageSecretToRevokeQueue( IServiceStoreConnection& connection, ServiceTransaction& inoutTransaction, uint64 accountID, string_view provider )
            {
                const LoginAccountSecretKey    secretKey{ accountID, provider };
                const optional<LoginRevokeKey> revokeKey = LoginRevokeKey::tryMake( provider, accountID );
                if ( revokeKey.has_value() == false )
                    return ServiceStoreResult::Invalid; // 제공자 이름에 '/' 가 들었다 — 다른 제공자의 대기열 키와 겹칠 수 있다
                ServiceRecord            raw;
                const ServiceStoreResult readResult = connection.readRecord( getAccountSecretTable(), secretKey.view(), raw );
                if ( readResult == ServiceStoreResult::NotFound )
                    return ServiceStoreResult::Ok;
                if ( readResult != ServiceStoreResult::Ok )
                    return readResult;
                inoutTransaction.erase( getAccountSecretTable(), secretKey.view(), raw._version );
                inoutTransaction.put( getRevokeTable(), revokeKey->view(), ServiceOpaqueTable::getBytes( raw ) );
                return ServiceStoreResult::Ok;
            }

            // 생성한 표시 이름의 꼬리는 계정 id 16진 16 자리 전체다. 뒤 4 · 6 자리만 쓰면 수백 명에서 이름이 겹쳐 이름 키를 쓰는 접속 맵 · 귓속말이 다른 계정으로 간다.
            // 계정 id 는 겹치지 않고 로그인 이름에는 `-` 가 없어 생성한 이름끼리도, 정식 계정 이름과도 겹치지 않는다. 가장 긴 이름(힌트 12 + 1 + 16)도 표시 이름 상한 32 안이다.
            static string makeGuestDisplayName( uint64 accountID )
            {
                StringBuilder<constant::buffer::kMax64> name;
                name.appendFormat( "%#%#", kGuestNamePrefix, ServiceKeyUtil::makeHex64( accountID ) );
                return name.toString();
            }

            /** @brief 제공자가 준 이름에서 ASCII 영숫자와 `_` 만 12자까지 남기고, "-" 와 계정 id 16진을 붙입니다. 이름이 없으면 "Player" 를 씁니다. */
            static string makePlatformDisplayName( string_view hint, uint64 accountID )
            {
                string name;
                for ( const utf8 ch : hint )
                {
                    if ( CharUtil::isIdentifierChar( ch ) )
                        name.push_back( ch );
                    if ( static_cast<int32>( name.size() ) >= kMaxHintNameSize )
                        break;
                }
                if ( name.empty() )
                    name = kPlayerNamePrefix;
                name.push_back( '-' );
                name += ServiceKeyUtil::makeHex64( accountID );
                return name;
            }

            /** @brief 0이 아닌 64비트 난수를 반환합니다. 0은 "없음" 을 뜻하기 때문입니다. */
            [[nodiscard]] static bool tryMakeNonZeroID( ILoginCrypto& crypto, uint64& outID )
            {
                for ( int32 attempt = 0; attempt < 4; ++attempt )
                {
                    uint8 arrByte[8];
                    if ( crypto.fillRandom( arrByte, 8 ) == false )
                        return false;
                    uint64 value = 0;
                    for ( int32 byteIndex = 0; byteIndex < 8; ++byteIndex )
                    {
                        value |= static_cast<uint64>( arrByte[byteIndex] ) << ( byteIndex * 8 );
                    }
                    if ( value != 0 )
                    {
                        outID = value;
                        return true;
                    }
                }
                return false;
            }

            /** @brief 프로필을 읽습니다. 없으면 NotFound 를 반환합니다. */
            static ServiceStoreResult readProfile( IServiceStoreConnection& connection, uint64 accountID, ProfileRecord& outProfile )
            {
                ServiceRecord            raw;
                const ServiceStoreResult read = connection.readRecord( getAccountIDTable(), LoginAccountKey{ accountID }.view(), raw );
                if ( read != ServiceStoreResult::Ok )
                    return read;
                if ( decodeProfile( raw, raw._version, outProfile ) == false )
                    return ServiceStoreResult::Unavailable;
                return ServiceStoreResult::Ok;
            }

            /**
             * @brief 이름 키 @p nameKey 의 계정을 읽어 @p hashResult 의 해시가 맞는지 봅니다(비밀번호 로그인과 탈퇴 재인증이 같이 쓴다).
             * @details 계산한 해시는 솔트 · 매개변수에만 달렸다. @p challenge 가 해시한 값과 계정의 것이 다르면(그사이 비밀번호 · 매개변수가 바뀌었다) @p outbHashStale 을 켜고 `kUnavailable` 이다.
             *          틀린 시도는 계정에 쓰지 않는다. 시도 셈은 서비스가 해시 전에 센다(계정을 잠그면 이름만 아는 남이 본인을 막는다).
             */
            static LoginServiceResult readVerifiedAccount( IServiceStoreConnection& connection, const string& nameKey, const LoginStoreLogic::PasswordHashChallenge& challenge, const LoginStoreLogic::PasswordHashResult& hashResult,
                                                           ServiceRecord& outRaw, AccountRecord& outAccount, bool& outbHashStale )
            {
                const ServiceStoreResult readResult = connection.readRecord( getAccountTable(), nameKey, outRaw );
                if ( readResult == ServiceStoreResult::NotFound )
                    return LoginResult::WrongCredentials; // 해시하는 사이 계정이 지워졌다
                if ( readResult != ServiceStoreResult::Ok )
                    return LoginServiceResult::fail( OnlineError::kUnavailable );
                if ( decodeAccount( outRaw, outAccount ) == false )
                    return LoginServiceResult::fail( OnlineError::kUnavailable );
                const PasswordHashParams& asked       = challenge._hashParams;
                const bool                bSameInputs = outAccount.getHashParams() == asked._params && Memory::compare( outAccount._arrSalt, asked._arrSalt, LoginConstant::kSaltSize ) == 0;
                if ( bSameInputs == false )
                {
                    outbHashStale = true;
                    return LoginServiceResult::fail( OnlineError::kUnavailable );
                }
                if ( SecureUtil::equalsConstantTime( hashResult._arrHash, outAccount._passwordHash.reveal(), LoginConstant::kPasswordHashSize ) == false )
                    return LoginResult::WrongCredentials;
                return LoginResult::Ok;
            }

            /**
             * @brief 세션 계정의 비밀번호 재인증을 봅니다. 비밀번호가 없는 계정(`_nameKey` 가 빈)은 확인할 비밀이 없어 Ok 이고, 있는 계정은 증명이 없거나 틀리면 `WrongCredentials` 입니다.
             * @details 확인한 해시가 낡았으면 `outbHashStale` 을 켜고 `kUnavailable` 이다(`readVerifiedAccount`).
             */
            static LoginServiceResult evaluatePasswordProof( IServiceStoreConnection& connection, const ProfileRecord& profile, const LoginStoreLogic::PasswordProof& proof, bool& outbHashStale )
            {
                if ( profile._nameKey.empty() )
                    return LoginResult::Ok;
                if ( proof.isPresent() == false )
                    return LoginResult::WrongCredentials;
                ServiceRecord record;
                AccountRecord account;
                return readVerifiedAccount( connection, profile._nameKey, *proof._pChallenge, *proof._pHashResult, record, account, outbHashStale );
            }

            /** @brief 계정의 외부 연결(제공자에서 주체 다이제스트로 가는 맵)을 읽습니다. */
            static ServiceStoreResult listAccountLinks( IServiceStoreConnection& connection, uint64 accountID, vector<ServiceRecord>& outListLink )
            {
                return ServiceRecordReader::readPage( connection, getAccountExternalTable(), LoginAccountExternalKey::makePrefix( accountID ), "", kMaxLinkCount, SortOrder::Ascending,
                                                      outListLink )
                    ._result;
            }

            static AccountIdentity makeIdentity( uint64 accountID, const ProfileRecord& profile )
            {
                AccountIdentity identity;
                identity._accountID   = accountID;
                identity._displayName = profile._displayName;
                identity._bGuest      = profile._bGuest;
                return identity;
            }

            static void fillGrantIdentity( uint64 accountID, const ProfileRecord& profile, LoginGrant& outGrant )
            {
                outGrant._identity    = makeIdentity( accountID, profile );
                outGrant._deletionDue = profile._deletionDue;
            }

            /** @brief 세션 @p sessionKey 를 읽고 토큰 다이제스트 @p arrDigest 와 상수 시간으로 맞춰 봅니다. 없거나 다르면 `InvalidToken` 입니다. */
            static LoginServiceResult readTokenSession( IServiceStoreConnection& connection, string_view sessionKey, const uint8 ( &arrDigest )[LoginConstant::kDigestSize],
                                                        ServiceRecord& outRaw, SessionRecord& outSession )
            {
                const ServiceStoreResult readResult = connection.readRecord( getSessionTable(), sessionKey, outRaw );
                if ( readResult == ServiceStoreResult::NotFound )
                    return LoginResult::InvalidToken;
                if ( readResult != ServiceStoreResult::Ok || decodeSession( outRaw, outSession ) == false )
                    return LoginServiceResult::fail( OnlineError::kUnavailable );
                if ( SecureUtil::equalsConstantTime( arrDigest, outSession._tokenDigest.reveal(), LoginConstant::kDigestSize ) == false )
                    return LoginResult::InvalidToken;
                return LoginResult::Ok;
            }

            static ServiceAuditEntry makeAuditEntry( uint64 accountID, const utf8* pAction, UnixMilliseconds now )
            {
                ServiceAuditEntry entry;
                entry._instigator = ServiceAuditLog::makeAccountInstigator( accountID );
                entry._action     = pAction;
                entry._subject    = entry._instigator;
                entry._time       = now.count() < 0 ? UnixMilliseconds{ 0 } : now;
                return entry;
            }

            /** @brief 계정 id 의 공개 신원을 반환합니다. 이름 인덱스 `AccountNameIndex` 가 다른 키트의 저장소 작업 안에서 부릅니다. */
            static ServiceStoreResult readIdentity( IServiceStoreConnection& connection, uint64 accountID, AccountIdentity& outIdentity )
            {
                LoginStoreLogicInternal::ProfileRecord profile;
                const ServiceStoreResult               readResult = LoginStoreLogicInternal::readProfile( connection, accountID, profile );
                if ( readResult != ServiceStoreResult::Ok )
                    return readResult;
                outIdentity = LoginStoreLogicInternal::makeIdentity( accountID, profile );
                return ServiceStoreResult::Ok;
            }

            /** @brief 정식 계정을 이름으로 찾습니다. 정식 계정은 소문자 로그인 이름이 곧 표시 이름입니다. 규칙에 맞지 않는 이름이면 NotFound 를 반환합니다. */
            static ServiceStoreResult readIdentityByDisplayName( IServiceStoreConnection& connection, string_view displayName, AccountIdentity& outIdentity )
            {
                using Internal = LoginStoreLogicInternal;
                string nameKey;
                if ( LoginStoreLogic::normalizeLoginName( displayName, nameKey ) == false )
                    return ServiceStoreResult::NotFound;
                ServiceRecord            accountRaw;
                const ServiceStoreResult readResult = connection.readRecord( Internal::getAccountTable(), nameKey, accountRaw );
                if ( readResult != ServiceStoreResult::Ok )
                    return readResult;
                Internal::AccountRecord account;
                if ( Internal::decodeAccount( accountRaw, account ) == false )
                    return ServiceStoreResult::Unavailable;
                return readIdentity( connection, account._accountID, outIdentity );
            }
        };

        /** @brief 탈퇴 훅 다시 돌기의 쪽 하나입니다. 묘비 한 쪽의 계정마다 훅을 부른다. 훅은 스스로 커밋하므로 트랜잭션에는 진행 줄만 들어간다. */
        class LoginDeletionReplayStep final : public ServiceBackfillRecord::IStep
        {
        public:
            LoginDeletionReplayStep( const IAccountDeletionListener& listener, UnixMilliseconds now )
                : _pListener{ &listener }
                , _now{ now }
            {
            }

            [[nodiscard]] ServiceStoreResult runPage( IServiceStoreConnection& connection, string_view cursor, int32 maxCount, ServiceTransaction& /*inoutTransaction*/,
                                                      ServiceBackfillRecord::IStep::Page& outPage ) override
            {
                vector<uint64>          listAccountID;
                const ServiceRecordPage page = LedgerStore::readDeletedAccounts( connection, cursor, maxCount, listAccountID );
                if ( page.isOk() == false )
                    return page._result;
                for ( const uint64 accountID : listAccountID )
                {
                    const ServiceStoreResult called = _pListener->onAccountDeleted( connection, accountID, _now );
                    if ( called != ServiceStoreResult::Ok )
                        return called;
                }
                outPage._nextCursor   = page._nextCursor;
                outPage._scannedCount = static_cast<int32>( listAccountID.size() );
                outPage._bHasMore     = page.hasMore();
                return ServiceStoreResult::Ok;
            }

        private:
            const IAccountDeletionListener* _pListener;
            UnixMilliseconds                _now;
        };

        /**
         * @brief 묘비 백필의 쪽 하나입니다. 계정 대상(`acct.`) 감사 줄을 훑어 탈퇴 줄(`kDeleteAction`)의 계정에 묘비도 프로필도 없으면 묘비 · 소각 대기 · 탈퇴 훅 대기열을 진행 줄과 한 트랜잭션에 붙인다.
         * @details 묘비와 키트 훅보다 먼저 지운 계정은 감사 줄만 남아, 묘비를 훑는 훅 다시 돌기가 닿지 못했다. 탈퇴 줄은 탈퇴 정리가 계정 지우기와 한 트랜잭션에 쓴 것이라 지운 증거다.
         *          프로필이 없어야 함은 커밋 조건이다. 그 id 로 살아 있는 계정에는 묘비를 세우지 않는다. 감사 보존 기간이 지나 탈퇴 줄이 지워진 계정은 찾지 못한다.
         */
        class LoginTombstoneBackfillStep final : public ServiceBackfillRecord::IStep
        {
        public:
            /// 쪽 하나가 읽는 감사 줄 상한. 줄마다 읽기 둘(묘비 · 프로필)까지 커밋 조건이 되고(`ServiceReadSetConnection`) 쪽 읽기와 진행 줄이 더 든다.
            /// 탈퇴 정리 상한(`_deleteCount`)과 따로 상한까지 읽는다 — 감사 보존 기간 안에 표를 다 돌아야 옛 탈퇴 계정이 남지 않는다.
            /// 쪽 크기 설정은 두지 않는다. 상한이 트랜잭션이라 올릴 값이 없고, 더 빨리 돌릴 운영 값은 회차 간격(`_deleteInterval`)이다
            static constexpr int32 kMaxLinesPerPage = ( ServiceTransaction::kMaxConditionCount - 2 ) / 2;

            [[nodiscard]] ServiceStoreResult runPage( IServiceStoreConnection& connection, string_view cursor, int32 maxCount, ServiceTransaction& inoutTransaction,
                                                      ServiceBackfillRecord::IStep::Page& outPage ) override
            {
                using Internal = LoginStoreLogicInternal;
                vector<ServiceRecord>   listLine;
                const ServiceRecordPage page = ServiceRecordReader::readPage( connection, ServiceAuditLog::getTable(), ServiceAuditLog::kAccountPrefix, cursor,
                                                                              MathUtil::min( maxCount, kMaxLinesPerPage ), SortOrder::Ascending, listLine );
                if ( page.isOk() == false )
                    return page._result;
                bool   bStoppedEarly = false;
                uint64 lastStagedID  = 0; // 한 계정의 줄은 키가 이어져 있다. 탈퇴 줄이 둘이어도 같은 키를 두 번 쓰지 않는다
                for ( const ServiceRecord& line : listLine )
                {
                    if ( _stagedCount == kMaxAccountsPerPage )
                    {
                        bStoppedEarly = true; // 남은 줄은 다음 쪽이 읽는다
                        break;
                    }
                    ++outPage._scannedCount;
                    outPage._nextCursor = line._key;

                    uint64           accountID = 0;
                    UnixMilliseconds deleted{};
                    if ( tryReadDeletion( line, accountID, deleted ) == false || accountID == lastStagedID )
                        continue;
                    bool                     bTombstone    = false;
                    const ServiceStoreResult tombstoneRead = LedgerStore::readIsAccountDeleted( connection, accountID, bTombstone );
                    if ( tombstoneRead != ServiceStoreResult::Ok )
                        return tombstoneRead;
                    if ( bTombstone )
                        continue; // 묘비가 생긴 뒤의 탈퇴다
                    const LoginAccountKey    accountKey{ accountID };
                    ServiceRecord            profile;
                    const ServiceStoreResult profileRead = connection.readRecord( Internal::getAccountIDTable(), accountKey.view(), profile );
                    if ( profileRead == ServiceStoreResult::Ok )
                        continue; // 그 id 로 살아 있는 계정이 있다
                    if ( profileRead != ServiceStoreResult::NotFound )
                        return profileRead;
                    inoutTransaction.requireVersion( Internal::getAccountIDTable(), accountKey.view(), ServiceRecord::kAbsentVersion );
                    LedgerStore::stageAccountDeletion( accountID, deleted.count(), inoutTransaction );
                    inoutTransaction.put( Internal::getDeletionListenerTable(), accountKey.view() ); // 모든 키트의 훅이 대기열로 돈다(`runAccountDeletionListener`)
                    lastStagedID = accountID;
                    ++_stagedCount;
                }
                outPage._bHasMore = bStoppedEarly || page.hasMore();
                return ServiceStoreResult::Ok;
            }

            int32 getStagedCount() const { return _stagedCount; }

        private:
            /**
             * @brief 감사 줄이 탈퇴 정리가 쓴 탈퇴 줄이면 그 계정과 지운 시각을 읽습니다.
             * @details 탈퇴 줄은 고유 값 앞 칸이 계정 id 이고 대상이 그 계정의 감사 이름이다(`LoginStoreLogic::deleteAccount`). 키가 그 모양인 줄만 풀어 동작 코드를 본다.
             */
            [[nodiscard]] static bool tryReadDeletion( const ServiceRecord& line, uint64& outAccountID, UnixMilliseconds& outDeleted )
            {
                string_view subject;
                uint64      uniqueLow = 0;
                if ( ServiceAuditLog::EntryKey::tryParse( line._key, subject, outDeleted, outAccountID, uniqueLow ) == false || outAccountID == 0 )
                    return false;
                const string accountSubject = ServiceAuditLog::makeAccountInstigator( outAccountID );
                if ( subject != string_view( accountSubject ) )
                    return false;
                ServiceAuditEntry entry;
                return ServiceAuditLog::getTable().decode( line, entry ) && string_view( entry._action ) == string_view( LoginStoreLogicInternal::kDeleteAction );
            }

            /// 쪽 하나가 대기열에 올리는 계정 상한. 계정마다 쓰기 셋(묘비 · 소각 대기 · 훅 대기열), 진행 줄 하나
            static constexpr int32 kMaxAccountsPerPage = ( ServiceTransaction::kMaxWriteCount - 1 ) / 3;

            int32 _stagedCount{ 0 };
        };
    } // namespace

    LoginStoreLogic::LoginStoreLogic( IServiceStoreConnection& connection, ILoginCrypto& crypto, const LoginLogicDesc& settings,
                                      const LoginTicketAuthority& ticketAuthority, LoginStoreResult& outResult )
        : _connection{ connection }
        , _crypto{ crypto }
        , _settings{ settings }
        , _ticketAuthority{ ticketAuthority }
        , _result{ outResult }
    {
    }

    bool LoginStoreLogic::normalizeLoginName( string_view loginName, string& outKey )
    {
        const int32 size = static_cast<int32>( loginName.size() );
        if ( size < LoginConstant::kMinLoginNameSize || LoginConstant::kMaxLoginNameSize < size )
            return false;
        outKey.clear();
        outKey.reserve( loginName.size() );
        for ( const utf8 ch : loginName )
        {
            if ( CharUtil::isIdentifierChar( ch ) == false )
                return false;
            outKey.push_back( CharUtil::toLower( ch ) );
        }
        return true;
    }

    LoginServiceResult LoginStoreLogic::validateNewCredential( const LoginCredential& credential )
    {
        using Internal = LoginStoreLogicInternal;
        string nameKey;
        if ( normalizeLoginName( credential._loginName, nameKey ) == false )
            return LoginResult::InvalidName;
        if ( Internal::isValidPassword( credential._password.reveal() ) == false )
            return LoginResult::InvalidPassword;
        return LoginResult::Ok;
    }

    LoginServiceResult LoginStoreLogic::registerAccount( const LoginCredential& credential, const PasswordHashRecord& prepared, uint64* pOutAccountID, uint64 seedAccountID )
    {
        using Internal = LoginStoreLogicInternal;
        string nameKey;
        if ( normalizeLoginName( credential._loginName, nameKey ) == false )
            return LoginResult::InvalidName;

        Internal::AccountRecord account;
        account._displayName = credential._loginName;
        account.setPasswordHash( prepared._hashParams, prepared._arrHash );

        Internal::ProfileRecord profile;
        profile._nameKey     = nameKey;
        profile._displayName = credential._loginName;
        return ServiceCommitRunner::run<LoginServiceResult>( _connection, "Account.Register", [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            account._accountID = seedAccountID;
            if ( seedAccountID == 0 && Internal::tryMakeNonZeroID( _crypto, account._accountID ) == false )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            ServiceTransaction transaction;
            transaction.put( Internal::getAccountTable(), nameKey, account, ServiceRecord::kAbsentVersion );
            transaction.put( Internal::getAccountIDTable(), LoginAccountKey{ account._accountID }.view(), profile, ServiceRecord::kAbsentVersion );
            LedgerStore::requireNoTombstone( account._accountID, transaction ); // 지운 계정의 id 는 다시 쓰지 않는다 — 겹치면 아래 Conflict 로 새 id 를 뽑는다
            ServiceCommitResult      info;
            const ServiceStoreResult result = ServiceCommitRunner::commitOnce( attempt, transaction, &info );
            if ( result == ServiceStoreResult::Conflict && info._conflictIndex == 0 )
                return LoginResult::NameTaken;
            const bool bSeedIDTaken = seedAccountID != 0 && info._conflictIndex > 0;
            if ( result == ServiceStoreResult::Conflict && bSeedIDTaken )
                return LoginServiceResult::fail( OnlineError::kInvalidRequest ); // 정한 id 를 이미 쓴다 — 다시 해도 같다
            if ( result == ServiceStoreResult::Conflict )
                return nullopt; // 계정 id 가 겹쳤으므로(확률 2^-64) 새 id 로 다시 시도한다. SQL 의 직렬화 실패(버전 -1)도 다시 본다
            if ( result != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            if ( pOutAccountID != nullptr )
                *pOutAccountID = account._accountID;
            return LoginResult::Ok;
        } );
    }

    LoginServiceResult LoginStoreLogic::readLoginChallenge( string_view loginName, PasswordHashChallenge& outChallenge )
    {
        outChallenge = PasswordHashChallenge{};
        // 없는 이름도 설정 매개변수와 빈 솔트로 해시를 한 번 치른다. 있는 이름과 비용 · 걸린 시간이 같아야 계정 열거가 안 된다.
        outChallenge._hashParams._params = _settings._passwordHashParams;
        if ( normalizeLoginName( loginName, outChallenge._nameKey ) == false )
            return LoginResult::Ok;
        return readAccountChallenge( outChallenge );
    }

    LoginServiceResult LoginStoreLogic::readAccountChallenge( PasswordHashChallenge& inoutChallenge )
    {
        using Internal = LoginStoreLogicInternal;
        ServiceRecord            accountRaw;
        const ServiceStoreResult readResult = _connection.readRecord( Internal::getAccountTable(), inoutChallenge._nameKey, accountRaw );
        if ( readResult == ServiceStoreResult::NotFound )
            return LoginResult::Ok;
        if ( readResult != ServiceStoreResult::Ok )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        Internal::AccountRecord account;
        if ( Internal::decodeAccount( accountRaw, account ) == false )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        inoutChallenge._hashParams    = account.getHashInput();
        inoutChallenge._bKnownAccount = SW_TRUE;
        inoutChallenge._bRehash       = account.getHashParams() != _settings._passwordHashParams ? SW_TRUE : SW_FALSE;
        return LoginResult::Ok;
    }

    LoginServiceResult LoginStoreLogic::readSessionChallenge( const LoginSessionToken& token, UnixMilliseconds now, PasswordHashChallenge& outChallenge )
    {
        using Internal                   = LoginStoreLogicInternal;
        outChallenge                     = PasswordHashChallenge{};
        outChallenge._hashParams._params = _settings._passwordHashParams;
        AccountIdentity          identity;
        const LoginServiceResult state = validateSession( token, now, identity );
        if ( state != LoginResult::Ok )
            return state;
        Internal::ProfileRecord profile;
        if ( Internal::readProfile( _connection, identity._accountID, profile ) != ServiceStoreResult::Ok )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        if ( profile._nameKey.empty() )
            return LoginResult::Ok; // 비밀번호가 없는 계정(게스트 · 외부 로그인만)이다 — 세션이 곧 증거라 확인할 비밀이 없다
        outChallenge._nameKey                  = profile._nameKey;
        const LoginServiceResult challengeRead = readAccountChallenge( outChallenge );
        if ( challengeRead != LoginResult::Ok )
            return challengeRead;
        if ( outChallenge._bKnownAccount == SW_FALSE )
            return LoginServiceResult::fail( OnlineError::kUnavailable ); // 프로필은 이름이 있다는데 비밀번호 레코드가 없다 — 어긋난 저장소이므로 확인 없이 지우지 않는다
        outChallenge._bRehash = SW_FALSE;                                 // 확인만 한다 — 새 솔트로 다시 해시하지 않는다
        return LoginResult::Ok;
    }

    LoginServiceResult LoginStoreLogic::passwordLogin( const PasswordHashChallenge& challenge, const PasswordHashResult& hashResult, UnixMilliseconds now, LoginGrant& outGrant,
                                                       bool& outbHashStale )
    {
        using Internal = LoginStoreLogicInternal;
        outGrant       = LoginGrant{};
        outbHashStale  = false;
        if ( challenge._bKnownAccount == SW_FALSE )
            return LoginResult::WrongCredentials;
        const string& nameKey = challenge._nameKey;

        return ServiceCommitRunner::run<LoginServiceResult>( _connection, "Account.Login", [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            // 같은 솔트 · 매개변수면 계산한 해시를 그대로 쓰고, 다르면 해시 단계부터 다시 한다(`outbHashStale`)
            ServiceRecord            accountRaw;
            Internal::AccountRecord  account;
            const LoginServiceResult verified = Internal::readVerifiedAccount( _connection, nameKey, challenge, hashResult, accountRaw, account, outbHashStale );
            if ( verified != LoginResult::Ok )
                return verified;

            const LoginServiceResult sanction = evaluateSanction( account._accountID, now, outGrant );
            if ( sanction != LoginResult::Ok )
                return sanction;
            Internal::ProfileRecord profile;
            if ( Internal::readProfile( _connection, account._accountID, profile ) != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );

            ServiceTransaction transaction;
            // 매개변수가 바뀐 계정이면 해시 단계가 새 솔트 · 설정 매개변수로 계산해 두었다 — 그 값으로 바꾼다. 그사이 설정이 또 바뀌었으면 다음 로그인이 한다.
            const bool bRehash = hashResult._bHasRehash == SW_TRUE && hashResult._rehash._hashParams._params == _settings._passwordHashParams && account.getHashParams() != _settings._passwordHashParams;
            if ( bRehash )
            {
                account.setPasswordHash( hashResult._rehash._hashParams, hashResult._rehash._arrHash );
                transaction.put( Internal::getAccountTable(), nameKey, account, accountRaw._version );
            }

            // 충돌(nullopt)은 같은 계정이 그사이 다른 곳에서 로그인했거나 계정 레코드가 바뀐 것이라 다시 읽는다(솔트 · 매개변수가 같으면 계산한 해시를 다시 쓴다)
            optional<LoginServiceResult> opened = commitSessionOpen( account._accountID, now, transaction, attempt, outGrant );
            if ( opened.has_value() == false || *opened != LoginResult::Ok )
                return opened;
            Internal::fillGrantIdentity( account._accountID, profile, outGrant );
            return LoginResult::Ok;
        } );
    }

    LoginServiceResult LoginStoreLogic::guestLogin( const uint8 ( &arrDeviceSecret )[LoginConstant::kDeviceSecretSize], UnixMilliseconds now, LoginGrant& outGrant )
    {
        using Internal = LoginStoreLogicInternal;
        outGrant       = LoginGrant{};
        string digestHex;
        if ( Internal::tryComputeGuestDigestHex( _crypto, arrDeviceSecret, digestHex ) == false )
            return LoginServiceResult::fail( OnlineError::kUnavailable );

        IdentityLogin identity;
        identity._bGuest    = true;
        identity._key       = digestHex;
        identity._digestHex = digestHex;
        return loginByIdentity( identity, now, outGrant );
    }

    LoginServiceResult LoginStoreLogic::platformLogin( string_view provider, string_view subject, string_view displayNameHint, const LoginLinkSecret* pLinkSecret, UnixMilliseconds now,
                                                       LoginGrant& outGrant )
    {
        using Internal = LoginStoreLogicInternal;
        outGrant       = LoginGrant{};
        if ( Internal::isValidExternalInput( provider, subject ) == false )
            return LoginServiceResult::fail( OnlineError::kInvalidRequest );
        const expected<Internal::ExternalIdentityKey, uint16> external = Internal::makeExternalKey( _crypto, provider, subject );
        if ( external.has_value() == false )
            return LoginServiceResult::fail( external.error() );

        IdentityLogin identity;
        identity._key             = external->_key.view();
        identity._digestHex       = external->_digestHex;
        identity._provider        = provider;
        identity._displayNameHint = displayNameHint;
        identity._pLinkSecret     = pLinkSecret;
        return loginByIdentity( identity, now, outGrant );
    }

    LoginServiceResult LoginStoreLogic::loginByIdentity( const IdentityLogin& identity, UnixMilliseconds now, LoginGrant& outGrant )
    {
        using Internal                = LoginStoreLogicInternal;
        const ServiceLinkTable& table = identity._bGuest ? Internal::getGuestTable() : Internal::getExternalTable();
        const utf8* const       pName = identity._bGuest ? "Account.GuestLogin" : "Account.PlatformLogin";
        return ServiceCommitRunner::run<LoginServiceResult>( _connection, pName, [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            uint64                   accountID = 0;
            const ServiceStoreResult linkRead  = table.read( _connection, identity._key, accountID );
            const bool               bCreate   = linkRead == ServiceStoreResult::NotFound;
            if ( bCreate == false && linkRead != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );

            ServiceTransaction      transaction;
            Internal::ProfileRecord profile;
            if ( bCreate )
            {
                if ( Internal::tryMakeNonZeroID( _crypto, accountID ) == false )
                    return LoginServiceResult::fail( OnlineError::kUnavailable );
                transaction.put( table, identity._key, accountID, ServiceRecord::kAbsentVersion );
                if ( identity._bGuest )
                {
                    profile._displayName    = Internal::makeGuestDisplayName( accountID );
                    profile._guestDigestHex = string( identity._digestHex );
                    profile._bGuest         = SW_TRUE;
                }
                else
                {
                    profile._displayName = Internal::makePlatformDisplayName( identity._displayNameHint, accountID );
                    transaction.put( Internal::getAccountExternalTable(), LoginAccountExternalKey{ accountID, identity._provider }.view(),
                                     LoginExternalSubjectRecord{ string( identity._digestHex ), {} }, ServiceRecord::kAbsentVersion );
                }
                transaction.put( Internal::getAccountIDTable(), LoginAccountKey{ accountID }.view(), profile, ServiceRecord::kAbsentVersion );
                LedgerStore::requireNoTombstone( accountID, transaction ); // 지운 계정의 id 는 다시 쓰지 않는다
            }
            else
            {
                if ( Internal::readProfile( _connection, accountID, profile ) != ServiceStoreResult::Ok )
                    return LoginServiceResult::fail( OnlineError::kUnavailable );
                const LoginServiceResult sanction = evaluateSanction( accountID, now, outGrant );
                if ( sanction != LoginResult::Ok )
                    return sanction;
            }

            Internal::stageLinkSecret( transaction, accountID, identity._provider, identity._pLinkSecret ); // 게스트는 비밀이 없어 아무것도 붙지 않는다
            // 충돌(nullopt)은 같은 신원이 그사이 계정을 만들었거나 다른 곳에서 로그인한 것이라 다시 읽는다
            optional<LoginServiceResult> opened = commitSessionOpen( accountID, now, transaction, attempt, outGrant );
            if ( opened.has_value() == false || *opened != LoginResult::Ok )
                return opened;
            Internal::fillGrantIdentity( accountID, profile, outGrant );
            outGrant._bCreated = bCreate ? SW_TRUE : SW_FALSE;
            return LoginResult::Ok;
        } );
    }

    LoginServiceResult LoginStoreLogic::resumeSession( const LoginSessionToken& token, UnixMilliseconds now, LoginGrant& outGrant )
    {
        using Internal = LoginStoreLogicInternal;
        outGrant       = LoginGrant{};
        const LoginSessionKey sessionKeyOwner{ token._sessionID };
        const string_view     sessionKey = sessionKeyOwner.view();
        uint8                 arrDigest[LoginConstant::kDigestSize];
        if ( Internal::tryComputeTokenDigest( _crypto, token._secret.reveal(), arrDigest ) == false )
            return LoginServiceResult::fail( OnlineError::kUnavailable );

        return ServiceCommitRunner::run<LoginServiceResult>( _connection, "Account.ResumeSession", [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            ServiceRecord            sessionRaw;
            Internal::SessionRecord  session;
            const LoginServiceResult matched = Internal::readTokenSession( _connection, sessionKey, arrDigest, sessionRaw, session );
            if ( matched != LoginResult::Ok )
                return matched;
            const LoginServiceResult state = Internal::evaluateSession( session, now );
            if ( state != LoginResult::Ok )
            {
                outGrant._revokeReason = session._revokeReason;
                return state;
            }
            const LoginServiceResult sanction = evaluateSanction( session._accountID, now, outGrant );
            if ( sanction != LoginResult::Ok )
                return sanction;
            // 신원은 비밀을 바꾸기 전에 읽는다. 못 읽었는데 빈 신원으로 Ok 를 주면 안 되고, 클라이언트가 가진 토큰도 살려 둬야 하기 때문이다. validateSession 과 같은 결과이다.
            Internal::ProfileRecord profile;
            if ( Internal::readProfile( _connection, session._accountID, profile ) != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );

            // 재접속할 때마다 비밀을 새로 바꾼다. 이전 토큰은 이 커밋으로 무효가 된다.
            LoginSessionToken rotated;
            rotated._sessionID     = token._sessionID;
            const bool bSecretMade = _crypto.fillRandom( rotated._secret.reveal(), LoginConstant::kTokenSecretSize );
            if ( bSecretMade == false || Internal::tryComputeTokenDigest( _crypto, rotated._secret.reveal(), session._tokenDigest.reveal() ) == false )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            session._resumeDeadline = UnixMilliseconds{};
            ++session._rotation;
            ServiceTransaction transaction;
            Internal::stageSession( transaction, sessionKey, session, sessionRaw._version );
            // 충돌이면 같은 토큰으로 그사이 돌아온 쪽이 있다. 다시 읽으면 비밀이 달라서 InvalidToken 이 된다
            optional<LoginServiceResult> answer = attempt.commitAnswer( transaction, LoginServiceResult{ LoginResult::Ok } );
            if ( answer.has_value() == false || *answer != LoginResult::Ok )
                return answer;

            _result._listOnline.push_back( LoginSessionRef{ session._accountID, token._sessionID, LoginRevokeReason::None } );
            _result._listEvent.push_back( LoginEvent{ session._accountID, token._sessionID, LoginRevokeReason::None, LoginEvent::Type::Resumed } );
            Internal::fillGrantIdentity( session._accountID, profile, outGrant );
            outGrant._token     = rotated;
            outGrant._expiresAt = session._expiresAt;
            return LoginResult::Ok;
        } );
    }

    LoginServiceResult LoginStoreLogic::validateSession( const LoginSessionToken& token, UnixMilliseconds now, AccountIdentity& outIdentity, LoginRevokeReason* pOutRevokeReason )
    {
        using Internal = LoginStoreLogicInternal;
        uint8 arrDigest[LoginConstant::kDigestSize];
        if ( Internal::tryComputeTokenDigest( _crypto, token._secret.reveal(), arrDigest ) == false )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        ServiceRecord            sessionRaw;
        Internal::SessionRecord  session;
        const LoginServiceResult matched = Internal::readTokenSession( _connection, LoginSessionKey{ token._sessionID }.view(), arrDigest, sessionRaw, session );
        if ( matched != LoginResult::Ok )
            return matched;
        const LoginServiceResult state = Internal::evaluateSession( session, now );
        if ( pOutRevokeReason != nullptr )
            *pOutRevokeReason = session._revokeReason;
        if ( state != LoginResult::Ok )
            return state;
        return LoginStoreLogicInternal::readIdentity( _connection, session._accountID, outIdentity ) == ServiceStoreResult::Ok ? LoginResult::Ok : LoginServiceResult::fail( OnlineError::kUnavailable );
    }

    LoginServiceResult LoginStoreLogic::logout( const LoginSessionToken& token, UnixMilliseconds now )
    {
        using Internal = LoginStoreLogicInternal;
        AccountIdentity          identity;
        const LoginServiceResult state = validateSession( token, now, identity );
        if ( state != LoginResult::Ok )
            return state;
        const LoginAccountKey    accountKeyOwner{ identity._accountID };
        const string_view        accountKey = accountKeyOwner.view();
        const LoginServiceResult erased     = ServiceCommitRunner::run<LoginServiceResult>( _connection, "Account.Logout", [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            ServiceTransaction transaction;
            transaction.erase( Internal::getSessionTable(), LoginSessionKey{ token._sessionID }.view() );
            uint64 linkedSessionID = 0;
            uint64 linkVersion     = ServiceRecord::kAbsentVersion;
            if ( Internal::getAccountSessionTable().read( attempt, accountKey, linkedSessionID, &linkVersion ) == ServiceStoreResult::Corrupt )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            if ( linkedSessionID == token._sessionID )
                transaction.erase( Internal::getAccountSessionTable(), accountKey, linkVersion );
            // 충돌이면 다른 쪽이 같은 계정의 세션을 건드렸다 — 지우지 않고 Ok 로 답하면 로그아웃한 토큰이 살아 있어 다시 읽는다
            return attempt.commitAnswer( transaction, LoginServiceResult{ LoginResult::Ok } );
        } );
        if ( erased != LoginResult::Ok )
            return erased;
        _result._listOffline.push_back( LoginSessionRef{ identity._accountID, token._sessionID, LoginRevokeReason::LoggedOut } );
        _result._listEvent.push_back( LoginEvent{ identity._accountID, token._sessionID, LoginRevokeReason::LoggedOut, LoginEvent::Type::LoggedOut } );
        return LoginResult::Ok;
    }

    void LoginStoreLogic::markDisconnected( uint64 sessionID, UnixMilliseconds now )
    {
        using Internal = LoginStoreLogicInternal;
        const LoginSessionKey sessionKeyOwner{ sessionID };
        const string_view     sessionKey = sessionKeyOwner.view();
        bool                  bReported  = false;
        const auto            start      = [&]( ServiceCommitAttempt& attempt ) -> ServiceStoreResult
        {
            ServiceRecord            sessionRaw;
            const ServiceStoreResult readResult = attempt.readRecord( Internal::getSessionTable(), sessionKey, sessionRaw );
            if ( readResult != ServiceStoreResult::Ok )
                return readResult;
            Internal::SessionRecord session;
            if ( Internal::decodeSession( sessionRaw, session ) == false )
                return ServiceStoreResult::Invalid;
            if ( bReported == false )
                _result._listDisconnected.push_back( LoginSessionRef{ session._accountID, sessionID, LoginRevokeReason::None } );
            bReported = true;
            if ( session._revokeReason != LoginRevokeReason::None || session._resumeDeadline != UnixMilliseconds{} )
                return ServiceStoreResult::Ok;
            session._resumeDeadline = now + _settings._reconnectGrace;
            ServiceTransaction transaction;
            Internal::stageSession( transaction, sessionKey, session, sessionRaw._version );
            return attempt.commit( transaction );
        };
        const ServiceStoreResult started = ServiceCommitRunner::runStatus<ServiceStoreResult>( _connection, "Account.MarkDisconnected", start );
        if ( ServiceStoreResultInfo::isReadAnswered( started ) == false ) // 없는 세션은 이미 로그아웃한 것이다
            SW_LOG_WARNING_ID( "LoginStoreLogic.SessionCouldNotStart", "session %# could not start its reconnect grace (store %#)", sessionKeyOwner.str().c_str(), static_cast<int32>( started ) );
    }

    LoginServiceResult LoginStoreLogic::revokeAccountSessions( uint64 accountID, LoginRevokeReason reason, UnixMilliseconds now )
    {
        return ServiceCommitRunner::run<LoginServiceResult>( _connection, "Account.RevokeSessions", [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            ServiceTransaction       transaction;
            uint64                   sessionID = 0;
            const LoginServiceResult staged    = stageSessionRevoke( accountID, reason, now, transaction, sessionID );
            if ( staged != LoginResult::Ok )
                return staged;
            if ( sessionID == 0 )
                return LoginResult::Ok;
            const optional<LoginServiceResult> answer = attempt.commitAnswer( transaction, LoginServiceResult{ LoginResult::Ok } );
            if ( answer.has_value() && *answer == LoginResult::Ok )
                _result._listRevoked.push_back( LoginSessionRef{ accountID, sessionID, reason } );
            return answer;
        } );
    }

    LoginServiceResult LoginStoreLogic::issueGameTicket( const LoginSessionToken& token, const hashed_string& serverID, UnixMilliseconds now, NetGameTicket& outTicket )
    {
        AccountIdentity          identity;
        const LoginServiceResult state = validateSession( token, now, identity );
        if ( state != LoginResult::Ok )
            return state;
        const bool bIssued = _ticketAuthority.issueTicket( identity._accountID, token._sessionID, serverID, now + _settings._ticketLifetime, outTicket );
        return bIssued ? LoginResult::Ok : LoginServiceResult::fail( OnlineError::kUnavailable );
    }

    LoginServiceResult LoginStoreLogic::linkCredential( const LoginSessionToken& token, const LoginCredential& credential, const PasswordHashRecord& prepared, UnixMilliseconds now,
                                                        AccountIdentity& outIdentity )
    {
        using Internal = LoginStoreLogicInternal;
        string nameKey;
        if ( normalizeLoginName( credential._loginName, nameKey ) == false )
            return LoginResult::InvalidName;
        AccountIdentity          identity;
        const LoginServiceResult state = validateSession( token, now, identity );
        if ( state != LoginResult::Ok )
            return state;

        Internal::AccountRecord account;
        account._accountID   = identity._accountID;
        account._displayName = credential._loginName;
        account.setPasswordHash( prepared._hashParams, prepared._arrHash );

        return ServiceCommitRunner::run<LoginServiceResult>( _connection, "Account.LinkCredential", [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            Internal::ProfileRecord profile;
            if ( Internal::readProfile( _connection, identity._accountID, profile ) != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            if ( profile._nameKey.empty() == false )
                return LoginResult::AlreadyLinked;
            const uint64 profileVersion = profile._version;
            profile._nameKey            = nameKey;
            profile._displayName        = credential._loginName;
            profile._bGuest             = SW_FALSE;
            ServiceTransaction transaction;
            transaction.put( Internal::getAccountTable(), nameKey, account, ServiceRecord::kAbsentVersion ); // 게스트 장치 줄은 남긴다 — 연동한 뒤에도 같은 장치가 게스트 비밀로 들어온다(외부 연동과 같다)
            transaction.put( Internal::getAccountIDTable(), LoginAccountKey{ identity._accountID }.view(), profile, profileVersion );
            ServiceAuditLog::stageEntry( transaction, Internal::makeAuditEntry( identity._accountID, "account.link.credential", now ), identity._accountID,
                                         profileVersion );
            ServiceCommitResult      info;
            const ServiceStoreResult commitResult = ServiceCommitRunner::commitOnce( attempt, transaction, &info );
            if ( commitResult == ServiceStoreResult::Conflict && info._conflictIndex == 0 )
                return LoginResult::AlreadyLinked; // 이름이 다른 계정의 것이므로 합치지 않는다
            if ( commitResult == ServiceStoreResult::Conflict )
                return nullopt;
            if ( commitResult != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            outIdentity = Internal::makeIdentity( identity._accountID, profile );
            return LoginResult::Ok;
        } );
    }

    ServiceStoreResult LoginStoreLogic::readIsLinked( IServiceStoreConnection& connection, ILoginCrypto& crypto, uint64 accountID, string_view provider, string_view subject, bool& outbLinked )
    {
        using Internal = LoginStoreLogicInternal;
        outbLinked     = false;
        if ( Internal::isValidExternalInput( provider, subject ) == false )
            return ServiceStoreResult::Ok; // 이런 제공자 · 주체로는 연동할 수 없다
        string digestHex;
        if ( Internal::tryComputeSubjectDigestHex( crypto, provider, subject, digestHex ) == false )
            return ServiceStoreResult::Unavailable;
        ServiceRecord            raw;
        const ServiceStoreResult read = connection.readRecord( Internal::getAccountExternalTable(), LoginAccountExternalKey{ accountID, provider }.view(), raw );
        if ( read == ServiceStoreResult::NotFound )
            return ServiceStoreResult::Ok;
        if ( read != ServiceStoreResult::Ok )
            return read;
        string stored;
        if ( Internal::decodeSubjectDigest( raw, stored ) == false )
            return ServiceStoreResult::Corrupt;
        outbLinked = stored == digestHex;
        return ServiceStoreResult::Ok;
    }

    LoginServiceResult LoginStoreLogic::linkPlatform( const LoginSessionToken& token, string_view provider, string_view subject, const LoginLinkSecret* pLinkSecret, UnixMilliseconds now,
                                                      AccountIdentity& outIdentity )
    {
        using Internal = LoginStoreLogicInternal;
        if ( Internal::isValidExternalInput( provider, subject ) == false )
            return LoginServiceResult::fail( OnlineError::kInvalidRequest ); // 세션을 읽기 전에 거절한다(세션이 틀려도 이 오류가 먼저다)
        AccountIdentity          identity;
        const LoginServiceResult state = validateSession( token, now, identity );
        if ( state != LoginResult::Ok )
            return state;
        const expected<Internal::ExternalIdentityKey, uint16> external = Internal::makeExternalKey( _crypto, provider, subject );
        if ( external.has_value() == false )
            return LoginServiceResult::fail( external.error() );

        return ServiceCommitRunner::run<LoginServiceResult>( _connection, "Account.LinkPlatform", [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            Internal::ProfileRecord profile;
            if ( Internal::readProfile( _connection, identity._accountID, profile ) != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            const uint64 profileVersion = profile._version;
            profile._bGuest             = SW_FALSE;
            ServiceTransaction transaction;
            transaction.put( Internal::getExternalTable(), external->_key.view(), identity._accountID, ServiceRecord::kAbsentVersion );
            transaction.put( Internal::getAccountExternalTable(), LoginAccountExternalKey{ identity._accountID, provider }.view(),
                             LoginExternalSubjectRecord{ external->_digestHex, {} }, ServiceRecord::kAbsentVersion );
            transaction.put( Internal::getAccountIDTable(), LoginAccountKey{ identity._accountID }.view(), profile, profileVersion );
            ServiceAuditEntry audit = Internal::makeAuditEntry( identity._accountID, "account.link.platform", now );
            audit._after            = string( provider );
            ServiceAuditLog::stageEntry( transaction, audit, identity._accountID, profileVersion );
            Internal::stageLinkSecret( transaction, identity._accountID, provider, pLinkSecret ); // 쓰기 번호가 뒤라서 위의 충돌 번호 판정(0 · 1)을 흔들지 않는다
            ServiceCommitResult      info;
            const ServiceStoreResult commitResult = ServiceCommitRunner::commitOnce( attempt, transaction, &info );
            const bool               bTaken       = commitResult == ServiceStoreResult::Conflict && ( info._conflictIndex == 0 || info._conflictIndex == 1 );
            if ( bTaken )
                return LoginResult::AlreadyLinked; // 그 주체가 다른 계정의 것이거나 이 계정에 그 제공자가 이미 있다
            if ( commitResult == ServiceStoreResult::Conflict )
                return nullopt;
            if ( commitResult != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            outIdentity = Internal::makeIdentity( identity._accountID, profile );
            return LoginResult::Ok;
        } );
    }

    LoginServiceResult LoginStoreLogic::unlinkPlatform( const LoginSessionToken& token, string_view provider, UnixMilliseconds now )
    {
        using Internal = LoginStoreLogicInternal;
        AccountIdentity          identity;
        const LoginServiceResult state = validateSession( token, now, identity );
        if ( state != LoginResult::Ok )
            return state;
        return ServiceCommitRunner::run<LoginServiceResult>( _connection, "Account.UnlinkPlatform", [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            Internal::ProfileRecord profile;
            if ( Internal::readProfile( _connection, identity._accountID, profile ) != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            vector<ServiceRecord> listLink;
            if ( Internal::listAccountLinks( _connection, identity._accountID, listLink ) != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            const LoginAccountExternalKey linkKey{ identity._accountID, provider };
            const string_view             linkKeyView = linkKey.view();
            const ServiceRecord*          pLink       = nullptr;
            for ( const ServiceRecord& link : listLink )
            {
                if ( string_view( link._key ) == linkKeyView )
                    pLink = &link;
            }
            if ( pLink == nullptr )
                return LoginResult::NotLinked;
            const int32 methodCount = static_cast<int32>( listLink.size() ) + ( profile._nameKey.empty() ? 0 : 1 );
            if ( methodCount <= 1 )
                return LoginResult::LastLoginMethod;
            optional<LoginExternalKey> externalKey;
            if ( Internal::tryReadStoredExternalKey( *pLink, provider, externalKey ) == false )
                return LoginServiceResult::fail( OnlineError::kUnavailable ); // 저장된 연동 레코드가 깨졌다 — 요청 잘못이 아니다
            ServiceTransaction transaction;
            transaction.erase( Internal::getAccountExternalTable(), linkKey.view(), pLink->_version );
            transaction.erase( Internal::getExternalTable(), externalKey->view() );
            if ( Internal::stageSecretToRevokeQueue( _connection, transaction, identity._accountID, provider ) != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            ServiceAuditEntry audit = Internal::makeAuditEntry( identity._accountID, "account.unlink.platform", now );
            audit._before           = string( provider );
            ServiceAuditLog::stageEntry( transaction, audit, identity._accountID, pLink->_version );
            return attempt.commitAnswer( transaction, LoginServiceResult{ LoginResult::Ok } );
        } );
    }

    LoginServiceResult LoginStoreLogic::listLinks( const LoginSessionToken& token, UnixMilliseconds now, AccountLinkSummary& outSummary )
    {
        using Internal = LoginStoreLogicInternal;
        outSummary     = AccountLinkSummary{};
        AccountIdentity          identity;
        const LoginServiceResult state = validateSession( token, now, identity );
        if ( state != LoginResult::Ok )
            return state;
        Internal::ProfileRecord profile;
        if ( Internal::readProfile( _connection, identity._accountID, profile ) != ServiceStoreResult::Ok )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        vector<ServiceRecord> listLink;
        if ( Internal::listAccountLinks( _connection, identity._accountID, listLink ) != ServiceStoreResult::Ok )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        uint64      ownerID = 0;
        string_view provider;
        for ( const ServiceRecord& link : listLink )
        {
            if ( LoginAccountExternalKey::tryParse( link._key, ownerID, provider ) )
                outSummary._listProvider.push_back( AccountLinkedProvider{ string( provider ) } );
        }
        outSummary._bHasCredential = profile._nameKey.empty() ? SW_FALSE : SW_TRUE;
        outSummary._bGuest         = profile._bGuest;
        outSummary._deletionDue    = profile._deletionDue;
        return LoginResult::Ok;
    }

    LoginServiceResult LoginStoreLogic::confirmPassword( const LoginSessionToken& token, const PasswordProof& proof, UnixMilliseconds now, bool& outbHashStale )
    {
        using Internal = LoginStoreLogicInternal;
        outbHashStale  = false;
        AccountIdentity          identity;
        const LoginServiceResult state = validateSession( token, now, identity );
        if ( state != LoginResult::Ok )
            return state;
        Internal::ProfileRecord profile;
        if ( Internal::readProfile( _connection, identity._accountID, profile ) != ServiceStoreResult::Ok )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        return Internal::evaluatePasswordProof( _connection, profile, proof, outbHashStale );
    }

    LoginServiceResult LoginStoreLogic::requestDeletion( const LoginSessionToken& token, const PasswordProof& proof, UnixMilliseconds now, UnixMilliseconds& outDue, bool& outbHashStale )
    {
        using Internal = LoginStoreLogicInternal;
        outDue         = UnixMilliseconds{ 0 };
        outbHashStale  = false;
        AccountIdentity          identity;
        const LoginServiceResult state = validateSession( token, now, identity );
        if ( state != LoginResult::Ok )
            return state;
        return ServiceCommitRunner::run<LoginServiceResult>( _connection, "Account.RequestDeletion", [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            Internal::ProfileRecord profile;
            if ( Internal::readProfile( _connection, identity._accountID, profile ) != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            // 비밀번호가 있는 계정은 세션 토큰만으로 지우지 않는다. 훔친 세션이 계정을 지우지 못하게 로그인과 같은 해시 확인을 요구한다(OWASP: 민감한 변경 앞의 재인증).
            const LoginServiceResult verified = Internal::evaluatePasswordProof( _connection, profile, proof, outbHashStale );
            if ( verified != LoginResult::Ok )
                return verified;
            const uint64 profileVersion = profile._version;
            if ( profile._deletionDue == UnixMilliseconds{} )
                profile._deletionDue = now + _settings._deletionGrace;
            ServiceTransaction transaction;
            transaction.put( Internal::getAccountIDTable(), LoginAccountKey{ identity._accountID }.view(), profile, profileVersion );
            transaction.put( Internal::getDeletionTable(), LoginDeletionKey{ profile._deletionDue, identity._accountID }.view() );
            uint64                   sessionID = 0;
            const LoginServiceResult staged    = stageSessionRevoke( identity._accountID, LoginRevokeReason::AccountDeleted, now, transaction, sessionID );
            if ( staged != LoginResult::Ok )
                return staged;
            ServiceAuditEntry audit = Internal::makeAuditEntry( identity._accountID, "account.delete.request", now );
            ServiceAuditLog::stageEntry( transaction, audit, identity._accountID, static_cast<uint64>( profile._deletionDue.count() ) );
            optional<LoginServiceResult> answer = attempt.commitAnswer( transaction, LoginServiceResult{ LoginResult::Ok } );
            if ( answer.has_value() == false || *answer != LoginResult::Ok )
                return answer;
            if ( sessionID != 0 )
                _result._listRevoked.push_back( LoginSessionRef{ identity._accountID, sessionID, LoginRevokeReason::AccountDeleted } );
            outDue = profile._deletionDue;
            return LoginResult::Ok;
        } );
    }

    LoginServiceResult LoginStoreLogic::cancelDeletion( const LoginSessionToken& token, UnixMilliseconds now )
    {
        using Internal = LoginStoreLogicInternal;
        AccountIdentity          identity;
        const LoginServiceResult state = validateSession( token, now, identity );
        if ( state != LoginResult::Ok )
            return state;
        return ServiceCommitRunner::run<LoginServiceResult>( _connection, "Account.CancelDeletion", [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            Internal::ProfileRecord profile;
            if ( Internal::readProfile( _connection, identity._accountID, profile ) != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            if ( profile._deletionDue == UnixMilliseconds{} )
                return LoginResult::Ok;
            const uint64           profileVersion = profile._version;
            const UnixMilliseconds due            = profile._deletionDue;
            profile._deletionDue                  = UnixMilliseconds{};
            ServiceTransaction transaction;
            transaction.put( Internal::getAccountIDTable(), LoginAccountKey{ identity._accountID }.view(), profile, profileVersion );
            transaction.erase( Internal::getDeletionTable(), LoginDeletionKey{ due, identity._accountID }.view() );
            ServiceAuditLog::stageEntry( transaction, Internal::makeAuditEntry( identity._accountID, "account.delete.cancel", now ), identity._accountID, profileVersion );
            return attempt.commitAnswer( transaction, LoginServiceResult{ LoginResult::Ok } );
        } );
    }

    int32 LoginStoreLogic::deleteDueAccounts( UnixMilliseconds now, int32 maxCount, const vector<AccountDeletionListenerEntry>& listAccountDeletionListener )
    {
        using Internal = LoginStoreLogicInternal;
        if ( maxCount <= 0 )
            return 0;
        backfillTombstone( now ); // 묘비보다 먼저 지운 계정을 아래 훅 대기열 · 소각에 올린다
        // 지우지 못한 항목(깨진 키 · 실패)은 대기열에 남고 세지 않는다. 앞 maxCount 개만 읽으면 그런 항목이 쌓인 머리가 뒤 계정을 영영 막으므로 다음 쪽으로 넘어간다
        int32 deletedCount = 0;
        (void)ServiceRecordReader::visitAll( _connection, Internal::getDeletionTable(), "", maxCount, [&]( const ServiceRecord& due ) -> bool
        {
            UnixMilliseconds dueAt{};
            uint64           accountID = 0;
            if ( LoginDeletionKey::tryParse( due._key, dueAt, accountID ) == false )
            {
                SW_LOG_WARNING_ID( "LoginStoreLogic.AccountDeletionKeyMalformed", "account deletion key '%#' is malformed", due._key.c_str() );
                return true;
            }
            if ( dueAt > now )
                return false; // 키 순서가 예약 시각 순서이므로 뒤의 항목은 모두 아직 지울 때가 아니다
            const LoginServiceResult deleted = deleteAccount( accountID, due._key, now );
            if ( deleted.hasError( OnlineError::kUnavailable ) )
                return false;
            deletedCount += deleted == LoginResult::Ok ? 1 : 0;
            return deletedCount < maxCount;
        } ); // 읽기 실패면 이번 회차는 여기까지다 — 대기열은 그대로 남아 다음 회차가 다시 본다
        runAccountDeletionListener( now, maxCount, listAccountDeletionListener );
        // 지운 계정의 잔액을 소각한다. 이번 회차에 지운 계정과 지난 회차에 다 태우지 못한 계정을 함께 본다
        int32 burnedCount = 0;
        (void)LedgerStore::burnDeletedAccounts( _connection, now.count(), maxCount, burnedCount ); // 저장소 문제면 소각 대기에 남아 다음 회차에 다시 본다
        return deletedCount;
    }

    void LoginStoreLogic::backfillTombstone( UnixMilliseconds now )
    {
        using Internal = LoginStoreLogicInternal;
        LoginTombstoneBackfillStep step;
        ServiceBackfillReport      report;
        // 배포 창은 0 이다. 묘비 없는 탈퇴는 묘비보다 옛 빌드만 남겼고, 순차 배포 중인 옛 빌드도 묘비를 세운다.
        // 서버 여럿이 같은 쪽을 돌면 진행 줄의 버전 조건으로 하나만 이긴다. 진 쪽 · 저장소 문제는 다음 회차가 같은 쪽부터 다시 돈다
        const ServiceStoreResult ran = ServiceBackfillRecord::runPage( _connection, Internal::getBackfillTable(), Internal::kTombstoneBackfillKey, Internal::kTombstoneBackfillVersion,
                                                                       Duration::zero(), now, LoginTombstoneBackfillStep::kMaxLinesPerPage, step, report );
        if ( ran == ServiceStoreResult::Ok && step.getStagedCount() > 0 )
            SW_LOG_INFO_ID( "LoginStoreLogic.TombstoneBackfilled", "묘비보다 먼저 탈퇴한 계정 %# 개에 묘비를 세우고 탈퇴 훅 대기열에 올렸다", step.getStagedCount() ); // 계정 id 는 남기지 않는다
    }

    ServiceStoreResult LoginStoreLogic::replayAccountDeletionListener( IServiceStoreConnection& connection, const vector<AccountDeletionListenerEntry>& listAccountDeletionListener, int32 maxCount,
                                                                       Duration rollout, UnixMilliseconds now, ServiceBackfillReport& outReport )
    {
        using Internal = LoginStoreLogicInternal;
        outReport      = ServiceBackfillReport{};
        bool bPageRead = false;
        for ( const AccountDeletionListenerEntry& entry : listAccountDeletionListener )
        {
            const uint32 version = entry._pListener->getVersion();
            if ( version <= IAccountDeletionListener::kFirstVersion )
                continue; // 판 1 은 탈퇴 때 대기열로만 돈다
            if ( bPageRead )
            {
                // 한 호출은 쪽 하나만 돈다. 남은 훅이 있으면 다음 호출이 잇는다
                bool                     bListenerDone = false;
                const ServiceStoreResult read          = ServiceBackfillRecord::readDone( connection, Internal::getDeletionReplayTable(), entry._kitName, version, bListenerDone );
                if ( read != ServiceStoreResult::Ok || bListenerDone == false )
                    return read;
                continue;
            }
            LoginDeletionReplayStep  step( *entry._pListener, now );
            ServiceBackfillReport    report;
            const ServiceStoreResult ran = ServiceBackfillRecord::runPage( connection, Internal::getDeletionReplayTable(), entry._kitName, version, rollout, now, maxCount, step, report );
            if ( ran != ServiceStoreResult::Ok )
                return ran;
            bPageRead = report._bRan;
            if ( report._bDone == false )
            {
                outReport = report;
                return ServiceStoreResult::Ok;
            }
            if ( report._bRan )
                SW_LOG_INFO_ID( "LoginStoreLogic.DeletionReplayFinished", "the after-delete hook of kit '%#' ran again for every deleted account (version %#)", entry._kitName.c_str(), version );
        }
        outReport._bDone = true;
        return ServiceStoreResult::Ok;
    }

    void LoginStoreLogic::runAccountDeletionListener( UnixMilliseconds now, int32 maxCount, const vector<AccountDeletionListenerEntry>& listAccountDeletionListener )
    {
        using Internal = LoginStoreLogicInternal;
        // 끝내지 못한 계정(깨진 키 · 덜 지운 훅)은 대기열에 남고 세지 않는다 — 앞 maxCount 개만 읽으면 그런 머리가 뒤 계정을 영영 막으므로 다음 쪽으로 넘어간다
        int32 doneCount = 0;
        (void)ServiceRecordReader::visitAll( _connection, Internal::getDeletionListenerTable(), "", maxCount, [&]( const ServiceRecord& queued ) -> bool
        {
            uint64 accountID = 0;
            if ( LoginAccountKey::tryParse( queued._key, accountID ) == false || accountID == 0 )
            {
                SW_LOG_WARNING_ID( "LoginStoreLogic.AccountDeletionKeyMalformed", "account after-delete key '%#' is malformed", queued._key.c_str() );
                return true;
            }
            bool bDone = true;
            for ( const AccountDeletionListenerEntry& entry : listAccountDeletionListener )
            {
                const ServiceStoreResult result = entry._pListener->onAccountDeleted( _connection, accountID, now );
                if ( result == ServiceStoreResult::Unavailable )
                    return false; // 저장소가 아프다 — 다음 회차에 처음부터 다시 본다(훅은 멱등)
                bDone = bDone && result == ServiceStoreResult::Ok;
            }
            if ( bDone == false )
                return true;
            ServiceTransaction done;
            done.erase( Internal::getDeletionListenerTable(), queued._key, queued._version );
            if ( ServiceCommitRunner::commitOnce( _connection, done ) == ServiceStoreResult::Unavailable )
                return false;
            ++doneCount;
            return doneCount < maxCount;
        } ); // 읽기 실패면 대기열은 그대로 남아 다음 회차가 다시 본다
    }

    LoginServiceResult LoginStoreLogic::deleteAccount( uint64 accountID, string_view deletionKey, UnixMilliseconds now )
    {
        using Internal = LoginStoreLogicInternal;
        Internal::ProfileRecord  profile;
        const ServiceStoreResult profileRead = Internal::readProfile( _connection, accountID, profile );
        const bool               bStale      = profileRead == ServiceStoreResult::NotFound || ( profileRead == ServiceStoreResult::Ok && profile._deletionDue == UnixMilliseconds{} );
        if ( bStale )
        {
            // 취소했거나 이미 지운 계정의 낡은 인덱스이므로 인덱스만 지운다.
            ServiceTransaction cleanup;
            cleanup.erase( Internal::getDeletionTable(), deletionKey );
            return ServiceCommitRunner::commitOnce( _connection, cleanup ) == ServiceStoreResult::Unavailable ? LoginServiceResult::fail( OnlineError::kUnavailable ) : LoginResult::NotLinked;
        }
        if ( profileRead != ServiceStoreResult::Ok )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        vector<ServiceRecord> listLink;
        if ( Internal::listAccountLinks( _connection, accountID, listLink ) != ServiceStoreResult::Ok )
            return LoginServiceResult::fail( OnlineError::kUnavailable );

        const LoginAccountKey accountKeyOwner{ accountID };
        const string_view     accountKey = accountKeyOwner.view();
        ServiceTransaction    transaction;
        transaction.erase( Internal::getAccountIDTable(), accountKey, profile._version );
        transaction.erase( Internal::getDeletionTable(), deletionKey );
        if ( profile._nameKey.empty() == false )
            transaction.erase( Internal::getAccountTable(), profile._nameKey );
        if ( profile._guestDigestHex.empty() == false )
            transaction.erase( Internal::getGuestTable(), profile._guestDigestHex );
        for ( const ServiceRecord& link : listLink )
        {
            uint64                     ownerID = 0;
            string_view                provider;
            optional<LoginExternalKey> externalKey;
            if ( LoginAccountExternalKey::tryParse( link._key, ownerID, provider ) == false || Internal::tryReadStoredExternalKey( link, provider, externalKey ) == false )
                return LoginServiceResult::fail( OnlineError::kUnavailable ); // 외부 연결을 남긴 채 계정을 지우지 않는다
            transaction.erase( Internal::getAccountExternalTable(), link._key );
            transaction.erase( Internal::getExternalTable(), externalKey->view() );
            // 연동 비밀(애플의 refresh token)은 계정과 함께 사라지기 전에 철회 대기열로 옮긴다 — 철회는 서비스가 제공자에 알린다.
            if ( Internal::stageSecretToRevokeQueue( _connection, transaction, accountID, provider ) != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
        }
        uint64                   sessionID = 0;
        const ServiceStoreResult linkRead  = Internal::getAccountSessionTable().read( _connection, accountKey, sessionID );
        if ( ServiceStoreResultInfo::isReadAnswered( linkRead ) == false )
            return LoginServiceResult::fail( OnlineError::kUnavailable ); // 세션을 놓친 채 계정을 지우지 않는다
        if ( linkRead == ServiceStoreResult::Ok )
        {
            transaction.erase( Internal::getAccountSessionTable(), accountKey );
            transaction.erase( Internal::getSessionTable(), LoginSessionKey{ sessionID }.view() );
        }
        // 원장 묘비와 소각 대기를 계정 지우기와 한 트랜잭션에 넣는다 — 탈퇴가 그사이 취소돼 이 커밋이 지면 잔액도 그대로다(Nakama DeleteAccount 의 지갑 · user_tombstone)
        LedgerStore::stageAccountDeletion( accountID, now.count(), transaction );
        transaction.put( Internal::getDeletionListenerTable(), accountKey ); // 키트 훅은 커밋 뒤 대기열로 돈다(`runAccountDeletionListener`)
        ServiceAuditEntry audit = Internal::makeAuditEntry( accountID, Internal::kDeleteAction, now );
        audit._instigator       = ServiceAuditLog::kSystemInstigator;
        ServiceAuditLog::stageEntry( transaction, audit, accountID, static_cast<uint64>( profile._deletionDue.count() ) ); // 고유 값 앞 칸(계정 id)은 묘비 백필이 읽는다
        const ServiceStoreResult commitResult = ServiceCommitRunner::commitOnce( _connection, transaction );
        if ( commitResult == ServiceStoreResult::Conflict )
            return LoginResult::NotLinked; // 그사이 취소했거나 로그인했으므로 다음 정리에서 다시 본다
        return commitResult == ServiceStoreResult::Ok ? LoginResult::Ok : LoginServiceResult::fail( OnlineError::kUnavailable );
    }

    void LoginStoreLogic::refreshSessions( const vector<LoginSessionRef>& listOnline, UnixMilliseconds now )
    {
        using Internal = LoginStoreLogicInternal;
        for ( const LoginSessionRef& online : listOnline )
        {
            ServiceRecord            sessionRaw;
            const ServiceStoreResult readResult = _connection.readRecord( Internal::getSessionTable(), LoginSessionKey{ online._sessionID }.view(), sessionRaw );
            if ( readResult == ServiceStoreResult::Unavailable )
                return; // 저장소에 문제가 있으면 아무도 끊지 않는다
            Internal::SessionRecord session;
            const bool              bReadable = readResult == ServiceStoreResult::Ok && Internal::decodeSession( sessionRaw, session );
            if ( bReadable && Internal::evaluateSession( session, now ) == LoginResult::Ok )
                continue;
            const LoginRevokeReason reason = bReadable ? session._revokeReason : LoginRevokeReason::Administrative;
            _result._listRevoked.push_back( LoginSessionRef{ online._accountID, online._sessionID, reason } );
        }
    }

    ServiceStoreResult LoginStoreLogic::listRevocations( IServiceStoreConnection& connection, string_view afterKey, int32 maxCount, ServiceScanPage<LoginRevocationEntry>& outPage )
    {
        using Internal = LoginStoreLogicInternal;
        outPage        = ServiceScanPage<LoginRevocationEntry>{};
        vector<ServiceRecord>   listRecord;
        const ServiceRecordPage page = ServiceRecordReader::readPage( connection, Internal::getRevokeTable(), "", afterKey, maxCount, SortOrder::Ascending, listRecord );
        if ( page.isOk() == false )
            return page._result;
        outPage._nextCursor                        = page._nextCursor;
        vector<LoginRevocationEntry>& outListEntry = outPage._listItem;
        for ( ServiceRecord& record : listRecord )
        {
            string_view provider;
            uint64      accountID = 0;
            if ( LoginRevokeKey::tryParse( record._key, provider, accountID ) == false )
            {
                SW_LOG_WARNING_ID( "LoginStoreLogic.LoginRevokeQueueKey", "login revoke queue key '%#' is malformed", record._key.c_str() );
                continue;
            }
            LoginRevocationEntry& entry = outListEntry.emplace_back();
            entry._provider             = string( provider ); // provider 는 record._key 를 보므로 키를 옮기기 전에 만든다
            entry._accountID            = accountID;
            entry._sealedSecret         = ServiceOpaqueTable::takeBytes( record ).release(); // 봉인된 암호문이라 평문이 아니다. 사본 없이 블록째 넘긴다
            entry._key                  = std::move( record._key );
        }
        return ServiceStoreResult::Ok;
    }

    bool LoginStoreLogic::openRevocationSecret( const LoginSecretVault& vault, const LoginRevocationEntry& entry, SecretText& outSecret )
    {
        const LoginAccountSecretKey key{ entry._accountID, string_view( entry._provider ) };
        if ( vault.open( entry._sealedSecret, key.view(), outSecret ) )
            return true;
        return vault.open( entry._sealedSecret, entry._provider, outSecret ); // 계정에 묶기 전에 쓴 값이다. 새 값은 이 문맥으로 풀리지 않는다
    }

    ServiceTTLRule LoginStoreLogic::makeSessionTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table           = LoginStoreLogicInternal::getSessionTable();
        rule._ttlIndexTable   = LoginStoreLogicInternal::getSessionExpiryTable();
        rule._expireAfter     = expireAfter;
        rule._pfnReadTime     = &LoginStoreLogicInternal::readSessionExpiryMs; // 지우기 전에 만료를 다시 본다 - 늘린 세션은 남긴다
        rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&LoginStoreLogicInternal::readSessionExpiryMs>();
        rule._backfillVersion = 0;
        return rule;
    }

    ServiceStoreResult LoginStoreLogic::removeRevocation( IServiceStoreConnection& connection, string_view key )
    {
        ServiceTransaction transaction;
        transaction.erase( LoginStoreLogicInternal::getRevokeTable(), key );
        return ServiceCommitRunner::commitOnce( connection, transaction );
    }

    LoginServiceResult LoginStoreLogic::evaluateSanction( uint64 accountID, UnixMilliseconds now, LoginGrant& outGrant )
    {
        ServiceSanctionState state;
        if ( ServiceSanctionStore::readState( _connection, accountID, state ) != ServiceStoreResult::Ok )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        const UnixMilliseconds blockedUntil = ServiceSanctionStore::getLoginBlockedUntil( state, now, _settings._serverScope );
        if ( blockedUntil == UnixMilliseconds{} )
            return LoginResult::Ok;
        _result._suspendedAccountID  = accountID;
        _result._appealExpiry        = now + _settings._appealSessionLifetime;
        outGrant._sanctionUntil      = blockedUntil;
        outGrant._sanctionReasonCode = state._reasonCode;
        return LoginResult::AccountSuspended;
    }

    LoginServiceResult LoginStoreLogic::readSanctions( uint64 accountID, UnixMilliseconds now, vector<AccountSanctionView>& outListSanction )
    {
        outListSanction.clear();
        ServiceSanctionState state;
        if ( ServiceSanctionStore::readState( _connection, accountID, state ) != ServiceStoreResult::Ok )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        for ( int32 index = 0; index < static_cast<int32>( ServiceSanctionType::Count ); ++index )
        {
            const ServiceSanctionType type = static_cast<ServiceSanctionType>( index );
            if ( ServiceSanctionStore::isActive( state, type, now ) )
                outListSanction.push_back( AccountSanctionView{ state._reasonCode, state._arrUntilByType[type], state._arrAppealCount[type], type } );
        }
        return LoginResult::Ok;
    }

    LoginServiceResult LoginStoreLogic::submitAppeal( uint64 accountID, ServiceSanctionType type, string_view text, UnixMilliseconds now )
    {
        if ( type >= ServiceSanctionType::Count )
            return LoginServiceResult::fail( OnlineError::kInvalidRequest );
        return ServiceCommitRunner::run<LoginServiceResult>( _connection, "Account.SubmitAppeal", [&]( ServiceCommitAttempt& attempt ) -> optional<LoginServiceResult>
        {
            ServiceSanctionState state;
            if ( ServiceSanctionStore::readState( attempt, accountID, state ) != ServiceStoreResult::Ok )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            if ( ServiceSanctionStore::isActive( state, type, now ) == false )
                return LoginServiceResult{ LoginResult::NotSanctioned };
            if ( state._arrAppealCount[type] >= _settings._maxAppealCount )
                return LoginServiceResult{ LoginResult::AppealLimitReached };
            ++state._arrAppealCount[type];

            ServiceReport report;
            report._category   = "appeal";
            report._reason     = EnumNameCache::getEnumText( type );
            report._reporterID = accountID;
            report._targetID   = accountID;
            report._created    = now;
            report._listLine.push_back( ServiceReportLine{ string{}, string( text ), accountID, now } );
            ServiceTransaction transaction;
            ServiceSanctionStore::stageWrite( transaction, accountID, state ); // 읽은 판이 조건이라 겹쳐 낸 신청이 횟수를 넘지 못한다
            // 키는 {낸 시각, 계정, 고유 값} 이다. 센 횟수를 실어야 같은 밀리초의 다음 신청이 앞 신청의 키와 겹치지 않는다
            const uint64 uniqueID = ( static_cast<uint64>( type ) << 32 ) | static_cast<uint64>( state._arrAppealCount[type] );
            if ( ServiceReportStore::stageOpen( transaction, report, uniqueID ) == false )
                return LoginServiceResult::fail( OnlineError::kInvalidRequest );
            return attempt.commitAnswer( transaction, LoginServiceResult{ LoginResult::Ok } );
        } );
    }

    LoginServiceResult LoginStoreLogic::stageSessionOpen( uint64 accountID, UnixMilliseconds now, ServiceTransaction& inoutTransaction, LoginSessionToken& outToken, UnixMilliseconds& outExpiresAt,
                                                          uint64& outReplacedSessionID )
    {
        using Internal       = LoginStoreLogicInternal;
        outReplacedSessionID = 0;
        const LoginAccountKey accountKeyOwner{ accountID };
        const string_view     accountKey   = accountKeyOwner.view();
        uint64                oldSessionID = 0;
        uint64                linkVersion  = ServiceRecord::kAbsentVersion;
        if ( ServiceStoreResultInfo::isReadAnswered( Internal::getAccountSessionTable().read( _connection, accountKey, oldSessionID, &linkVersion ) ) == false )
            return LoginServiceResult::fail( OnlineError::kUnavailable ); // 깨진 연결을 없음으로 보면 앞 세션이 산 채로 새 세션이 열린다
        if ( oldSessionID != 0 )
        {
            ServiceRecord            oldSessionRaw;
            const LoginSessionKey    oldSessionKeyOwner{ oldSessionID };
            const string_view        oldSessionKey = oldSessionKeyOwner.view();
            const ServiceStoreResult readResult    = _connection.readRecord( Internal::getSessionTable(), oldSessionKey, oldSessionRaw );
            if ( ServiceStoreResultInfo::isReadAnswered( readResult ) == false )
                return LoginServiceResult::fail( OnlineError::kUnavailable );
            Internal::SessionRecord oldSession;
            const bool              bOldReadable = readResult == ServiceStoreResult::Ok && Internal::decodeSession( oldSessionRaw, oldSession );
            const bool              bOldLive     = bOldReadable && Internal::evaluateSession( oldSession, now ) == LoginResult::Ok;
            if ( bOldLive ) // 새 로그인이 이전 세션을 밀어낸다(MMO 의 관례, 사용자가 정한 정책)
            {
                Internal::stageRevokedSession( inoutTransaction, oldSessionKey, oldSession, LoginRevokeReason::DuplicateLogin, now + _settings._tombstoneLifetime, oldSessionRaw._version );
                outReplacedSessionID = oldSessionID;
            }
        }

        const bool bIDMade = Internal::tryMakeNonZeroID( _crypto, outToken._sessionID );
        if ( bIDMade == false || _crypto.fillRandom( outToken._secret.reveal(), LoginConstant::kTokenSecretSize ) == false )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        Internal::SessionRecord session;
        session._accountID = accountID;
        session._issuedAt  = now;
        session._expiresAt = now + _settings._sessionLifetime;
        if ( Internal::tryComputeTokenDigest( _crypto, outToken._secret.reveal(), session._tokenDigest.reveal() ) == false )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        Internal::stageSession( inoutTransaction, LoginSessionKey{ outToken._sessionID }.view(), session, ServiceRecord::kAbsentVersion );
        inoutTransaction.put( Internal::getAccountSessionTable(), accountKey, outToken._sessionID, linkVersion );
        outExpiresAt = session._expiresAt;
        return LoginResult::Ok;
    }

    optional<LoginServiceResult> LoginStoreLogic::commitSessionOpen( uint64 accountID, UnixMilliseconds now, ServiceTransaction& inoutTransaction, ServiceCommitAttempt& attempt, LoginGrant& outGrant )
    {
        LoginSessionToken        token;
        UnixMilliseconds         expiresAt{};
        uint64                   replacedSessionID = 0;
        const LoginServiceResult staged            = stageSessionOpen( accountID, now, inoutTransaction, token, expiresAt, replacedSessionID );
        if ( staged != LoginResult::Ok )
            return staged;
        // 저장소 오류는 적용됐는지 알 수 없어 kUnavailable 이다. 클라이언트가 다시 로그인하면 그 세션을 밀어낸다
        optional<LoginServiceResult> answer = attempt.commitAnswer( inoutTransaction, LoginServiceResult{ LoginResult::Ok } );
        if ( answer.has_value() == false || *answer != LoginResult::Ok )
            return answer;

        if ( replacedSessionID != 0 )
            _result._listRevoked.push_back( LoginSessionRef{ accountID, replacedSessionID, LoginRevokeReason::DuplicateLogin } );
        _result._listOnline.push_back( LoginSessionRef{ accountID, token._sessionID, LoginRevokeReason::None } );
        _result._listEvent.push_back( LoginEvent{ accountID, token._sessionID, LoginRevokeReason::None, LoginEvent::Type::LoggedIn } );
        outGrant._token             = token;
        outGrant._expiresAt         = expiresAt;
        outGrant._replacedSessionID = replacedSessionID;
        return LoginResult::Ok;
    }

    LoginServiceResult LoginStoreLogic::stageSessionRevoke( uint64 accountID, LoginRevokeReason reason, UnixMilliseconds now, ServiceTransaction& inoutTransaction, uint64& outSessionID )
    {
        using Internal = LoginStoreLogicInternal;
        outSessionID   = 0;
        const LoginAccountKey    accountKeyOwner{ accountID };
        const string_view        accountKey  = accountKeyOwner.view();
        uint64                   sessionID   = 0;
        uint64                   linkVersion = ServiceRecord::kAbsentVersion;
        const ServiceStoreResult linkRead    = Internal::getAccountSessionTable().read( _connection, accountKey, sessionID, &linkVersion );
        if ( linkRead == ServiceStoreResult::NotFound )
            return LoginResult::Ok;
        if ( linkRead != ServiceStoreResult::Ok )
            return LoginServiceResult::fail( OnlineError::kUnavailable ); // 없는 세션을 지운 셈 치면 정지 · 강제 종료가 산 세션을 남긴다
        const LoginSessionKey    sessionKeyOwner{ sessionID };
        const string_view        sessionKey = sessionKeyOwner.view();
        ServiceRecord            sessionRaw;
        const ServiceStoreResult readResult = _connection.readRecord( Internal::getSessionTable(), sessionKey, sessionRaw );
        if ( readResult == ServiceStoreResult::NotFound )
        {
            inoutTransaction.erase( Internal::getAccountSessionTable(), accountKey, linkVersion );
            return LoginResult::Ok;
        }
        if ( readResult != ServiceStoreResult::Ok )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        Internal::SessionRecord session;
        if ( Internal::decodeSession( sessionRaw, session ) == false )
            return LoginServiceResult::fail( OnlineError::kUnavailable );
        Internal::stageRevokedSession( inoutTransaction, sessionKey, session, reason, now + _settings._tombstoneLifetime, sessionRaw._version );
        inoutTransaction.erase( Internal::getAccountSessionTable(), accountKey, linkVersion );
        outSessionID = sessionID;
        return LoginResult::Ok;
    }

    ServiceStoreResult AccountNameIndex::readIdentityByDisplayName( IServiceStoreConnection& connection, string_view displayName, AccountIdentity& outIdentity ) const
    {
        return LoginStoreLogicInternal::readIdentityByDisplayName( connection, displayName, outIdentity );
    }

    ServiceStoreResult AccountNameIndex::readIdentity( IServiceStoreConnection& connection, AccountID accountID, AccountIdentity& outIdentity ) const
    {
        return LoginStoreLogicInternal::readIdentity( connection, accountID, outIdentity );
    }

    AccountExternalLinks::AccountExternalLinks( ILoginCrypto* pCrypto )
        : _pCrypto{ pCrypto }
    {
    }

    ServiceStoreResult AccountExternalLinks::readIsLinked( IServiceStoreConnection& connection, AccountID accountID, string_view provider, string_view subject, bool& outbLinked ) const
    {
        return LoginStoreLogic::readIsLinked( connection, *_pCrypto, accountID, provider, subject, outbLinked );
    }
} // namespace sw

#include "LoginStoreLogic.cpp.gen.inl"
