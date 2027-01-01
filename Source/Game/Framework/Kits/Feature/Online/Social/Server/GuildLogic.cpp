#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Social/Server/GuildLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_map.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/GuildStoreRecord.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialLogic.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceReadSetConnection.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include <algorithm>

namespace sw
{
    /** @brief 작업 하나가 정한 결과입니다. 서비스가 완료, 알림, 이벤트로 나눕니다. */
    struct GuildResult : GuildReplyContent
    {
        vector<AccountID> _listNotifyMember{}; ///< GuildChanged 를 받을 멤버이다
        AccountID         _invitedID{ kInvalidAccountID };
        AccountID         _joinedID{ kInvalidAccountID };
        AccountID         _leftID{ kInvalidAccountID };
        AccountID         _attachedID{ kInvalidAccountID };
        uint64            _guildID{ 0 };
    };

    namespace
    {
        /** @brief 멤버(`social_guild_member`) 키 `<길드>/<계정>` 입니다. */
        constexpr utf8 kGuildMemberKeyLayout[] = "%x/%x";
        /** @brief 초대(`social_guild_invite`) 키 `<계정>/<길드>` 입니다. 받은 사람 앞으로 열거한다. */
        constexpr utf8 kGuildInviteKeyLayout[] = "%x/%x";
        /** @brief 가입 신청(`social_guild_application`) 키 `<길드>/<계정>` 입니다. */
        constexpr utf8 kGuildApplicationKeyLayout[] = "%x/%x";
        /** @brief 신청의 역색인(`social_account_application`) 키 `<계정>/<길드>` 입니다. 신청 키의 칸을 뒤집은 것이다. */
        constexpr utf8 kGuildAccountApplicationKeyLayout[] = "%x/%x";
        /** @brief 맡긴 사람(`social_guild_depositor`) 키 `<길드>/<맡긴 사람>` 입니다. */
        constexpr utf8 kGuildDepositorKeyLayout[] = "%x/%x";
        /** @brief 꺼내기 허용(`social_guild_storage_grant`) 키 `<길드>/<맡긴 사람>/<받는 계정>/<자산>` 입니다. 맡긴 사람의 허용은 `<길드>/<맡긴 사람>/` 로 열거한다. */
        constexpr utf8 kGuildGrantKeyLayout[] = "%x/%x/%x/%s";
        /** @brief 길드(`social_guild`) 키 `<길드 16진>` 입니다. */
        constexpr utf8 kGuildKeyLayout[] = "%x";
        /** @brief 계정의 길드 링크(`social_account_guild`) 키 `<계정 16진>` 입니다. */
        constexpr utf8 kGuildAccountKeyLayout[] = "%x";
        using GuildKey                          = ServiceKey<kGuildKeyLayout>;
        using GuildAccountKey                   = ServiceKey<kGuildAccountKeyLayout>;
        using GuildMemberKey                    = ServiceKey<kGuildMemberKeyLayout>;
        using GuildInviteKey                    = ServiceKey<kGuildInviteKeyLayout>;
        using GuildApplicationKey               = ServiceKey<kGuildApplicationKeyLayout>;
        using GuildAccountApplicationKey        = ServiceKey<kGuildAccountApplicationKeyLayout>;
        using GuildDepositorKey                 = ServiceKey<kGuildDepositorKeyLayout>;
        using GuildGrantKey                     = ServiceKey<kGuildGrantKeyLayout>;

        /** @brief 활동 요청이 읽은 거점 하나입니다. */
        struct GuildBaseState
        {
            GuildBaseStoreRecord _record{};
            uint64               _version{ ServiceRecord::kAbsentVersion };
            uint8                _bSettled{ SW_FALSE }; ///< 해산한 길드와 끝난 전쟁을 정리했다(`GuildLogicInternal::settleBase`)
            uint8                _bDirty{ SW_FALSE };
        };

        /** @brief 활동 요청 하나가 읽은 상태입니다. 읽을 때 지난 일(날짜 · 퀘스트 기간 · 만료 버프 · 내 길드가 낀 거점의 끝난 전쟁)을 정리해 두고, 커밋할 때만 저장합니다. */
        struct GuildActivityState
        {
            GuildActivityStoreRecord        _guild;
            GuildAccountActivityStoreRecord _account;
            vector<GuildBaseState>          _listBase; ///< 정책의 `_listBase` 와 같은 순서이다
            uint64                          _guildVersion{ 0 };
            uint64                          _accountVersion{ 0 };
        };

        struct GuildLogicInternal
        {
            static constexpr int64       kMaxExperience  = static_cast<int64>( 1 ) << 53; ///< 경험치 상한이다. 넘으면 상한에 멈춘다
            static constexpr const utf8* kSequenceKey    = "guild";
            static constexpr uint32      kFirstPrintable = 0x20u;
            static constexpr uint32      kDeleteChar     = 0x7Fu;
            static constexpr const utf8* kStorageDomain  = "guild";
            static constexpr const utf8* kDepositReason  = "guild.deposit";
            static constexpr const utf8* kWithdrawReason = "guild.withdraw";
            static constexpr const utf8* kRefundReason   = "guild.refund"; ///< 떠나거나 내보내진 멤버에게 그의 몫을 돌려준다
            static constexpr const utf8* kDonateReason   = "guild.donate"; ///< 납품한 재화는 태운다
            static constexpr int32       kGrantPageSize  = 128;            ///< 길드의 허용 전체를 훑을 때(떠나는 멤버가 받은 허용 지우기) 한 번에 읽는 수이다
            /// 신청 표를 끝까지 훑을 때 한 번에 읽는 수이다. 읽은 쪽마다 읽기 집합의 범위 조건이 하나씩 붙으므로(상한 `kMaxConditionCount`) 크게 잡는다 — 죽은 신청은 TTL 쓸기가 지워 쪽 수가 늘지 않는다
            static constexpr int32 kApplicationPageSize = 256;
            static constexpr int64 kMillisecondsPerDay  = Duration::fromDays( 1 ).toMilliseconds();

            /// 허용 부여 · 회수의 멱등 기록 범위다. 주인은 맡긴 사람(요청한 계정)이다. 회수가 허용 기록을 지워도 이 기록은 남아 늦게 다시 온 부여를 가린다
            static constexpr const utf8* kGrantScope = "guild.grant";

            /** @brief 길드 창고 보유자(`esc/guild/<길드 16진>`)입니다. 이전 가능 자산의 공용 창고입니다. */
            static LedgerHolder makeStorageHolder( uint64 guildID ) { return LedgerHolder::makeEscrow( kStorageDomain, ServiceKeyUtil::makeHex64( guildID ) ); }

            /**
             * @brief 맡긴 사람별 창고 보유자(`esc/guild/<길드 16진>.<계정 16진>`)입니다. 이전 불가 자산이 듭니다.
             * @details 섞이면 누가 맡긴 몫인지 잃으므로 보유자를 나눈다. 공용 창고의 잔액 키 앞(`esc/guild/<길드 16진>/`)과 겹치지 않는다.
             */
            static LedgerHolder makeDepositorHolder( uint64 guildID, AccountID depositorID )
            {
                string token = ServiceKeyUtil::makeHex64( guildID );
                token.push_back( '.' );
                ServiceKeyUtil::appendHex64( token, depositorID );
                return LedgerHolder::makeEscrow( kStorageDomain, token );
            }

            /** @brief 꺼내기 허용의 남은 한도입니다. 부여 · 회수의 재전송은 멱등 기록(`ServiceIdempotency`)이 가리므로 기록에는 한도만 둡니다. */
            static GuildGrantStoreRecord encodeGrant( int64 remaining )
            {
                GuildGrantStoreRecord record;
                record._remaining = remaining;
                return record;
            }

            [[nodiscard]] static bool decodeGrant( const ServiceRecord& raw, int64& outRemaining )
            {
                GuildGrantStoreRecord record;
                if ( GuildLogic::getGrantTable().decode( raw, record ) == false )
                    return false;
                outRemaining = record._remaining;
                return true;
            }

            /**
             * @brief 저장소에서 읽은 신청 키 `<길드>/<계정>` 의 역색인 줄 `<계정>/<길드>` 를 지우는 쓰기를 붙입니다.
             * @details 모양이 다른 키(깨진 레코드)는 건너뛴다. 역색인 줄은 id 로만 만들어 그런 키의 짝이 없다.
             */
            static void removeAccountApplication( ServiceTransaction& inoutTransaction, string_view applicationKey )
            {
                uint64 guildID   = 0;
                uint64 accountID = 0;
                if ( GuildApplicationKey::tryParse( applicationKey, guildID, accountID ) )
                    inoutTransaction.erase( GuildLogic::getAccountApplicationTable(), GuildAccountApplicationKey{ accountID, guildID }.view() );
            }

            /** @brief 이름 키를 만듭니다. ASCII 는 소문자로 바꾼 뒤 모든 바이트를 16진 문자열로 바꾸므로 한글 이름도 키 규칙 안에 들어옵니다. 24바이트는 48글자가 됩니다. */
            static string makeNameKey( string_view name )
            {
                string key;
                for ( const utf8 character : name )
                {
                    const uint8 byte = static_cast<uint8>( CharUtil::toLower( character ) );
                    HexUtil::appendBytes( key, &byte, 1 );
                }
                return key;
            }

            static GuildStoreRecord encodeGuild( const GuildInfo& info )
            {
                GuildStoreRecord record;
                record._name         = info._name;
                record._announcement = info._announcement;
                record._masterID     = info._masterID;
                record._created      = info._created;
                record._memberCount  = info._memberCount;
                record._experience   = info._experience;
                record._bOpenToApply = info._bOpenToApply;
                return record;
            }

            [[nodiscard]] static bool decodeGuild( const ServiceRecord& raw, uint64 guildID, GuildInfo& outInfo )
            {
                GuildStoreRecord record;
                if ( GuildLogic::getGuildTable().decode( raw, record ) == false )
                    return false;
                outInfo._guildID      = guildID;
                outInfo._name         = std::move( record._name );
                outInfo._announcement = std::move( record._announcement );
                outInfo._masterID     = record._masterID;
                outInfo._created      = record._created;
                outInfo._memberCount  = record._memberCount;
                outInfo._experience   = record._experience;
                outInfo._bOpenToApply = record._bOpenToApply;
                return true;
            }

            static GuildMemberStoreRecord encodeMember( GuildRole role, UnixMilliseconds joined )
            {
                GuildMemberStoreRecord record;
                record._role   = role;
                record._joined = joined;
                return record;
            }

            [[nodiscard]] static bool decodeMember( const ServiceRecord& raw, GuildMember& outMember )
            {
                GuildMemberStoreRecord record;
                if ( GuildLogic::getMemberTable().decode( raw, record ) == false || record._role == GuildRole::Count )
                    return false;
                outMember._role   = record._role;
                outMember._joined = record._joined;
                return true;
            }

            /** @brief 길드 @p guildID 를 읽어 @p outInfo 로 옮깁니다. 없거나 읽히지 않으면 false 입니다. */
            [[nodiscard]] static bool readGuild( IServiceStoreConnection& connection, uint64 guildID, ServiceRecord& outRecord, GuildInfo& outInfo )
            {
                return connection.readRecord( GuildLogic::getGuildTable(), GuildKey{ guildID }.view(), outRecord ) == ServiceStoreResult::Ok && decodeGuild( outRecord, guildID, outInfo );
            }

            /** @brief 길드 @p guildID 의 멤버 @p accountID 를 읽습니다. 없거나 읽히지 않으면 false 입니다. */
            [[nodiscard]] static bool readMember( IServiceStoreConnection& connection, uint64 guildID, AccountID accountID, ServiceRecord& outRecord, GuildMember& outMember )
            {
                return connection.readRecord( GuildLogic::getMemberTable(), GuildMemberKey{ guildID, accountID }.view(), outRecord ) == ServiceStoreResult::Ok &&
                       decodeMember( outRecord, outMember );
            }

            /** @brief @p accountID 를 길드 @p guildID 의 새 멤버로 쓰는 두 줄(멤버 · 계정 → 길드)을 붙입니다. 둘 다 없어야 한다는 조건이다. */
            static void stageJoin( ServiceTransaction& inoutTransaction, uint64 guildID, AccountID accountID, UnixMilliseconds now )
            {
                inoutTransaction.put( GuildLogic::getMemberTable(), GuildMemberKey{ guildID, accountID }.view(), encodeMember( GuildRole::Member, now ), ServiceRecord::kAbsentVersion );
                inoutTransaction.put( GuildLogic::getAccountGuildTable(), GuildAccountKey{ accountID }.view(), guildID, ServiceRecord::kAbsentVersion );
            }

            static GuildInviteStoreRecord encodeInvite( AccountID inviterID, UnixMilliseconds expires )
            {
                GuildInviteStoreRecord record;
                record._inviterID = inviterID;
                record._expires   = expires;
                return record;
            }

            static GuildApplicationStoreRecord encodeApplication( UnixMilliseconds applied, UnixMilliseconds expires )
            {
                GuildApplicationStoreRecord record;
                record._applied = applied;
                record._expires = expires;
                return record;
            }

            [[nodiscard]] static bool decodeApplication( const ServiceRecord& raw, UnixMilliseconds& outApplied, UnixMilliseconds& outExpires )
            {
                GuildApplicationStoreRecord record;
                if ( GuildLogic::getApplicationTable().decode( raw, record ) == false )
                    return false;
                outApplied = record._applied;
                outExpires = record._expires;
                return true;
            }

            /** @brief 초대 레코드의 만료 시각을 읽습니다(수락 · 계정 지우기 · 보존 쓸기). */
            [[nodiscard]] static bool decodeInviteExpiry( const ServiceRecord& raw, UnixMilliseconds& outExpires )
            {
                GuildInviteStoreRecord record;
                if ( GuildLogic::getInviteTable().decode( raw, record ) == false )
                    return false;
                outExpires = record._expires;
                return true;
            }

            /** @brief 가입 신청 레코드의 만료 시각을 읽습니다(TTL 쓸기). */
            [[nodiscard]] static bool readApplicationExpiryMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                UnixMilliseconds applied;
                return decodeApplication( record, applied, outTime );
            }

            /** @brief TTL 쓸기가 지우는 신청의 역색인 `<계정>/<길드>` 를 같은 트랜잭션에서 지웁니다 — 빼면 만료된 신청마다 역색인 줄이 탈퇴 때까지 남는다. */
            static ServiceStoreResult stageApplicationRemoval( IServiceStoreConnection&, const vector<const ServiceRecord*>& listErased, ServiceTransaction& inoutTransaction )
            {
                for ( const ServiceRecord* pRecord : listErased )
                {
                    removeAccountApplication( inoutTransaction, pRecord->_key );
                }
                return ServiceStoreResult::Ok;
            }

            // 여기부터 활동 규칙이다 — 저장소를 건드리지 않거나 읽기만 한다.

            static int64 addCapped( int64 value, int64 amount ) { return amount >= kMaxExperience - value ? kMaxExperience : value + amount; }

            static int64 applyBonus( int64 amount, int32 percent ) { return addCapped( amount, amount * percent / constant::ratio::kPercent<int64> ); }

            /** @brief 켜 둔 버프와 가진 거점이 주는 @p effect 의 합(%)입니다. */
            static int32 computeBonus( const GuildActivitySettings& policy, const GuildActivityState& state, uint64 guildID, GuildEffect effect )
            {
                int32 percent = 0;
                for ( const GuildBuffState& buff : state._guild._listBuff )
                {
                    const GuildBuffDef* pDef = VectorUtil::findBy<&GuildBuffDef::_id>( policy._listBuff, buff._id );
                    if ( pDef != nullptr && pDef->_effect == effect )
                        percent += pDef->_percent;
                }
                for ( size_t index = 0; index < policy._listBase.size(); ++index )
                {
                    if ( policy._listBase[index]._effect == effect && state._listBase[index]._record._ownerID == guildID )
                        percent += policy._listBase[index]._percent;
                }
                return percent;
            }

            /** @brief 경험치와 길드 자금을 보너스를 얹어 더합니다. */
            static void grant( const GuildActivitySettings& policy, GuildActivityState& inoutState, GuildInfo& inoutInfo, int32 experiencePercent, int64 experience, int64 funds )
            {
                const int32 experienceBonus = computeBonus( policy, inoutState, inoutInfo._guildID, GuildEffect::ExperienceBonus );
                const int32 fundsBonus      = computeBonus( policy, inoutState, inoutInfo._guildID, GuildEffect::FundsBonus );
                inoutInfo._experience       = addCapped( inoutInfo._experience, applyBonus( experience * experiencePercent / constant::ratio::kPercent<int64>, experienceBonus ) );
                inoutState._guild._funds    = addCapped( inoutState._guild._funds, applyBonus( funds, fundsBonus ) );
            }

            /** @brief @p metric 퀘스트를 @p amount 만큼 진행합니다. 목표에 처음 닿으면 보상합니다. */
            static void advanceQuests( const GuildActivitySettings& policy, GuildActivityState& inoutState, GuildInfo& inoutInfo, int32 experiencePercent, GuildQuestMetric metric,
                                       int64 amount )
            {
                for ( const GuildQuestDef& def : policy._listQuest )
                {
                    if ( def._metric != metric )
                        continue;
                    GuildQuestProgress* pProgress = VectorUtil::findBy<&GuildQuestProgress::_id>( inoutState._guild._listQuest, def._id );
                    if ( pProgress == nullptr )
                    {
                        inoutState._guild._listQuest.emplace_back();
                        pProgress      = &inoutState._guild._listQuest.back();
                        pProgress->_id = def._id;
                    }
                    pProgress->_progress = MathUtil::min( def._target, addCapped( pProgress->_progress, amount ) );
                    if ( pProgress->_bRewarded == SW_TRUE || pProgress->_progress < def._target )
                        continue;
                    pProgress->_bRewarded = SW_TRUE;
                    grant( policy, inoutState, inoutInfo, experiencePercent, def._experience, def._funds );
                }
            }

            static void clearWar( GuildBaseStoreRecord& inoutBase )
            {
                inoutBase._attackerID    = 0;
                inoutBase._ownerScore    = 0;
                inoutBase._attackerScore = 0;
                inoutBase._warEnds       = UnixMilliseconds{};
            }

            /** @brief 끝난 전쟁을 정산합니다. 점수가 더 많아야 도전자가 가져가며(동점은 방어 승), 끝난 시각부터 보호 기간이 붙습니다. */
            static void resolveWar( GuildBaseStoreRecord& inoutBase, UnixMilliseconds now, Duration protection )
            {
                if ( inoutBase._attackerID == 0 || now < inoutBase._warEnds )
                    return;
                if ( inoutBase._attackerScore > inoutBase._ownerScore )
                    inoutBase._ownerID = inoutBase._attackerID;
                inoutBase._protectedUntil = inoutBase._warEnds + protection;
                clearWar( inoutBase );
            }

            /** @brief 길드가 아직 있는지 봅니다. 해산했으면 NotFound 입니다. */
            static ServiceStoreResult findGuild( IServiceStoreConnection& connection, uint64 guildID )
            {
                ServiceRecord            record;
                const ServiceStoreResult read = connection.readRecord( GuildLogic::getGuildTable(), GuildKey{ guildID }.view(), record );
                return ServiceStoreResultInfo::isReadAnswered( read ) ? read : ServiceStoreResult::Unavailable;
            }

            /**
             * @brief 거점 표를 쪽으로 읽어 정책의 거점마다 레코드를 맞춥니다. 정리(`settleBase`)는 하지 않습니다.
             * @details 거점마다 읽으면 커밋 조건이 하나씩 붙어 거점 수가 저장소 상한(`ServiceTransaction::kMaxConditionCount`)에 묶인다. 쪽 하나는 범위 조건 하나다.
             */
            static ServiceStoreResult readBases( IServiceStoreConnection& connection, const GuildActivitySettings& policy, vector<GuildBaseState>& outListBase )
            {
                unordered_map<string_view, size_t> mapIndex;
                for ( size_t index = 0; index < policy._listBase.size(); ++index )
                {
                    mapIndex.emplace( string_view( policy._listBase[index]._id ), index );
                }
                outListBase.assign( policy._listBase.size(), GuildBaseState{} );
                bool                     bDecoded = true;
                const ServiceStoreResult listed =
                    ServiceRecordReader::visitAll( connection, GuildLogic::getBaseTable(), "", OnlineLimit::kMaxListPage, [&]( const ServiceRecord& record )
                {
                    const auto indexIt = mapIndex.find( string_view( record._key ) );
                    if ( indexIt == mapIndex.end() )
                        return true; // 설정에서 뺀 거점이다
                    GuildBaseState& base = outListBase[indexIt->second];
                    base._version        = record._version;
                    bDecoded             = GuildLogic::getBaseTable().decode( record, base._record );
                    return bDecoded;
                } );
                return listed == ServiceStoreResult::Ok && bDecoded ? ServiceStoreResult::Ok : ServiceStoreResult::Unavailable;
            }

            /** @brief 거점 하나에서 해산한 길드의 점유 · 도전을 지우고 끝난 전쟁을 정산합니다. 이미 했으면 아무것도 하지 않습니다. */
            static ServiceStoreResult settleBase( IServiceStoreConnection& connection, const GuildActivitySettings& policy, UnixMilliseconds now, GuildBaseState& inoutBase )
            {
                if ( inoutBase._bSettled == SW_TRUE )
                    return ServiceStoreResult::Ok;
                GuildBaseStoreRecord base = inoutBase._record;
                if ( base._attackerID != 0 )
                {
                    const ServiceStoreResult attacker = findGuild( connection, base._attackerID );
                    if ( attacker == ServiceStoreResult::Unavailable )
                        return attacker;
                    if ( attacker == ServiceStoreResult::NotFound )
                        clearWar( base );
                }
                if ( base._ownerID != 0 )
                {
                    const ServiceStoreResult owner = findGuild( connection, base._ownerID );
                    if ( owner == ServiceStoreResult::Unavailable )
                        return owner;
                    if ( owner == ServiceStoreResult::NotFound )
                    {
                        base._ownerID = base._attackerID; // 방어할 길드가 없으면 도전자가 가진다
                        clearWar( base );
                    }
                }
                resolveWar( base, now, policy._baseProtection );
                inoutBase._record   = std::move( base );
                inoutBase._bSettled = SW_TRUE;
                return ServiceStoreResult::Ok;
            }

            static GuildActivityInfo makeView( const GuildActivitySettings& policy, const GuildActivityState& state, const GuildInfo& info, GuildRole role, int32 level )
            {
                GuildActivityInfo view;
                view._guildID            = info._guildID;
                view._funds              = state._guild._funds;
                view._experience         = info._experience;
                view._donatedToday       = state._account._donated;
                view._dailyDonationLimit = policy._dailyDonationLimit;
                view._contribution       = state._account._contribution;
                view._level              = level;
                view._role               = role;
                view._bCheckedIn         = state._account._bCheckedIn;
                for ( const GuildQuestDef& def : policy._listQuest )
                {
                    const GuildQuestProgress* pProgress = VectorUtil::findBy<&GuildQuestProgress::_id>( state._guild._listQuest, def._id );
                    view._listQuest.push_back( GuildQuestView{ def._id, def._metric, pProgress != nullptr ? pProgress->_progress : 0, def._target } );
                }
                for ( const GuildBuffDef& def : policy._listBuff )
                {
                    const GuildBuffState* pBuff = VectorUtil::findBy<&GuildBuffState::_id>( state._guild._listBuff, def._id );
                    view._listBuff.push_back(
                        GuildBuffView{ def._id, def._effect, def._percent, def._cost, def._minLevel, pBuff != nullptr ? pBuff->_expires : UnixMilliseconds{} } );
                }
                for ( size_t index = 0; index < policy._listBase.size(); ++index )
                {
                    const GuildBaseDef&         def  = policy._listBase[index];
                    const GuildBaseStoreRecord& base = state._listBase[index]._record;
                    view._listBase.push_back( GuildBaseView{ def._id, def._effect, def._percent, def._cost, def._minLevel, def._tier, base._ownerID, base._attackerID, base._ownerScore,
                                                             base._attackerScore, base._warEnds } );
                }
                return view;
            }

            // 여기부터 탈퇴 정리의 저장 부분이다 — 단계마다 커밋하므로 중간에 멈춰도 다음 회차가 남은 것부터 다시 한다.

            /** @brief 길드 @p guildID 의 허용 중 @p accountID 가 주거나(@p bAll 이면 모두) 받은 것을 지웁니다. */
            static ServiceStoreResult removeGrants( IServiceStoreConnection& connection, uint64 guildID, AccountID accountID, bool bAll )
            {
                ServiceTransaction       transaction;
                ServiceStoreResult       committed = ServiceStoreResult::Ok;
                const ServiceStoreResult listed    = ServiceRecordReader::visitAll( connection, GuildLogic::getGrantTable(), GuildGrantKey::makePrefix( guildID ), GuildLogicInternal::kGrantPageSize,
                                                                                    [&]( const ServiceRecord& record )
                {
                    uint64      keyGuildID  = 0;
                    AccountID   depositorID = kInvalidAccountID;
                    AccountID   granteeID   = kInvalidAccountID;
                    string_view assetID;
                    const bool  bParsed   = GuildGrantKey::tryParse( record._key, keyGuildID, depositorID, granteeID, assetID );
                    const bool  bInvolved = bAll || ( bParsed && ( depositorID == accountID || granteeID == accountID ) );
                    if ( bInvolved == false )
                        return true;
                    transaction.erase( GuildLogic::getGrantTable(), record._key, record._version );
                    committed = ServiceCommitRunner::commitWhenFull( connection, transaction ); // 쓰기 상한마다 나눠 커밋한다(지우기는 원자성이 없어도 된다)
                    return committed == ServiceStoreResult::Ok;
                } );
                if ( committed != ServiceStoreResult::Ok )
                    return committed;
                if ( listed != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                return ServiceCommitRunner::commitRemaining( connection, transaction );
            }

            /** @brief 맡긴 사람 @p depositorID 의 몫을 소각하고 맡긴 사람 기록을 지웁니다. */
            static ServiceStoreResult burnShare( IServiceStoreConnection& connection, uint64 guildID, AccountID depositorID, AccountID deletedID, UnixMilliseconds now )
            {
                using Internal = GuildLogicInternal;
                StringBuilder<constant::buffer::kMax128> journalPrefixBuilder;
                journalPrefixBuilder.appendFormat( "%#/guild.share.%#.%#.", LedgerJournalKey::makeAccountScope( deletedID ), ServiceKeyUtil::makeHex64( guildID ),
                                                   ServiceKeyUtil::makeHex64( depositorID ) );
                const string             journalPrefix = journalPrefixBuilder.toString();
                const ServiceStoreResult burned        = LedgerStore::burnEscrow( connection, Internal::makeDepositorHolder( guildID, depositorID ), journalPrefix, now );
                if ( burned != ServiceStoreResult::Ok )
                    return burned;
                ServiceTransaction transaction;
                transaction.erase( GuildLogic::getDepositorTable(), GuildDepositorKey{ guildID, depositorID }.view() );
                return ServiceCommitRunner::commitOnce( connection, transaction );
            }

            /** @brief 남은 멤버 중 다음 길드장(가장 높은 역할, 같으면 먼저 들어온 사람, 같으면 작은 id)을 고릅니다. 없으면 false 입니다. */
            static bool chooseSuccessor( const vector<ServiceRecord>& listMemberRecord, AccountID deletedID, AccountID& outSuccessorID, GuildMember& outMember,
                                         uint64& outVersion )
            {
                bool bFound = false;
                for ( const ServiceRecord& record : listMemberRecord )
                {
                    GuildMember member;
                    uint64      keyGuildID       = 0;
                    AccountID   memberID         = kInvalidAccountID;
                    const bool  bRemainingMember = GuildMemberKey::tryParse( record._key, keyGuildID, memberID ) && memberID != deletedID;
                    if ( bRemainingMember == false || GuildLogicInternal::decodeMember( record, member ) == false )
                        continue;
                    const bool bBetter = bFound == false || member._role > outMember._role ||
                                         ( member._role == outMember._role && ( member._joined < outMember._joined ||
                                                                                ( member._joined == outMember._joined && memberID < outSuccessorID ) ) );
                    if ( bBetter == false )
                        continue;
                    bFound         = true;
                    outSuccessorID = memberID;
                    outMember      = member;
                    outVersion     = record._version;
                }
                return bFound;
            }

            /** @brief 길드 @p guildID 에서 지운 계정 @p accountID 를 뺍니다. 몫을 소각하고, 길드장이면 넘기거나 해산합니다. */
            static ServiceStoreResult removeMembership( IServiceStoreConnection& connection, uint64 guildID, AccountID accountID, const ServiceRecord& selfGuildRecord, UnixMilliseconds now )
            {
                using Internal                       = GuildLogicInternal;
                const string             guildKey    = GuildKey{ guildID }.str();
                const string             guildPrefix = GuildMemberKey::makePrefix( guildID ); // 멤버 · 맡긴 사람 표가 같은 `<길드>/` 앞을 쓴다
                const GuildMemberKey     memberKey{ guildID, accountID };
                ServiceRecord            guildRecord;
                ServiceRecord            memberRecord;
                GuildInfo                info;
                GuildMember              selfMember;
                const ServiceStoreResult guildRead  = connection.readRecord( GuildLogic::getGuildTable(), guildKey, guildRecord );
                const ServiceStoreResult memberRead = connection.readRecord( GuildLogic::getMemberTable(), memberKey.view(), memberRecord );
                if ( guildRead == ServiceStoreResult::Unavailable || memberRead == ServiceStoreResult::Unavailable )
                    return ServiceStoreResult::Unavailable;
                const bool               bGuildOk           = guildRead == ServiceStoreResult::Ok && Internal::decodeGuild( guildRecord, guildID, info );
                const bool               bMemberOk          = memberRead == ServiceStoreResult::Ok && Internal::decodeMember( memberRecord, selfMember );
                const ServiceStoreResult removeGrantsResult = removeGrants( connection, guildID, accountID, false );
                if ( removeGrantsResult != ServiceStoreResult::Ok )
                    return removeGrantsResult;
                const ServiceStoreResult share = burnShare( connection, guildID, accountID, accountID, now );
                if ( share != ServiceStoreResult::Ok )
                    return share;
                ServiceTransaction transaction;
                transaction.erase( GuildLogic::getAccountGuildTable(), GuildAccountKey{ accountID }.view(), selfGuildRecord._version );
                if ( memberRead == ServiceStoreResult::Ok )
                    transaction.erase( GuildLogic::getMemberTable(), memberKey.view(), memberRecord._version );
                if ( bGuildOk == false )
                    return ServiceCommitRunner::commitOnce( connection, transaction ); // 길드가 이미 없다 — 계정 쪽 줄만 지운다
                const bool bMaster = bMemberOk && selfMember._role == GuildRole::Master;
                if ( bMaster && info._memberCount <= 1 )
                {
                    // 혼자 남은 길드장이다 — 공용 창고 · 남은 몫을 소각하고 길드를 해산한다(돌려줄 사람이 없다)
                    StringBuilder<constant::buffer::kMax128> storagePrefixBuilder;
                    storagePrefixBuilder.appendFormat( "%#/guild.storage.%#.", LedgerJournalKey::makeAccountScope( accountID ), guildKey );
                    const string             storagePrefix = storagePrefixBuilder.toString();
                    const ServiceStoreResult storage       = LedgerStore::burnEscrow( connection, Internal::makeStorageHolder( guildID ), storagePrefix, now );
                    if ( storage != ServiceStoreResult::Ok )
                        return storage;
                    // 맡긴 몫을 끝까지 태운다 — 한 쪽만 보면 뒤의 몫이 해산한 길드에 남는다
                    ServiceStoreResult       burned = ServiceStoreResult::Ok;
                    const ServiceStoreResult listed =
                        ServiceRecordReader::visitAll( connection, GuildLogic::getDepositorTable(), guildPrefix, GuildLimit::kMaxMember, [&]( const ServiceRecord& record )
                    {
                        uint64    keyGuildID  = 0;
                        AccountID depositorID = kInvalidAccountID;
                        if ( GuildDepositorKey::tryParse( record._key, keyGuildID, depositorID ) == false )
                            return true;
                        burned = burnShare( connection, guildID, depositorID, accountID, now );
                        return burned == ServiceStoreResult::Ok;
                    } );
                    if ( listed != ServiceStoreResult::Ok )
                        return ServiceStoreResult::Unavailable;
                    if ( burned != ServiceStoreResult::Ok )
                        return burned;
                    const ServiceStoreResult grants = removeGrants( connection, guildID, accountID, true );
                    if ( grants != ServiceStoreResult::Ok )
                        return grants;
                    transaction.erase( GuildLogic::getGuildTable(), guildKey, guildRecord._version );
                    transaction.erase( GuildLogic::getNameTable(), Internal::makeNameKey( info._name ) );
                    transaction.erase( GuildLogic::getActivityTable(), guildKey );
                    return ServiceCommitRunner::commitOnce( connection, transaction );
                }
                if ( bMaster )
                {
                    vector<ServiceRecord> listMemberRecord;
                    if ( ServiceRecordReader::readPage( connection, GuildLogic::getMemberTable(), guildPrefix, "", GuildLimit::kMaxMember, SortOrder::Ascending, listMemberRecord )._result != ServiceStoreResult::Ok )
                        return ServiceStoreResult::Unavailable;
                    AccountID   successorID = kInvalidAccountID;
                    GuildMember successor;
                    uint64      successorVersion = 0;
                    if ( chooseSuccessor( listMemberRecord, accountID, successorID, successor, successorVersion ) )
                    {
                        transaction.put( GuildLogic::getMemberTable(), GuildMemberKey{ guildID, successorID }.view(), Internal::encodeMember( GuildRole::Master, successor._joined ),
                                         successorVersion );
                        info._masterID = successorID;
                    }
                }
                info._memberCount = info._memberCount > 0 ? info._memberCount - 1 : 0;
                transaction.put( GuildLogic::getGuildTable(), guildKey, Internal::encodeGuild( info ), guildRecord._version );
                return ServiceCommitRunner::commitOnce( connection, transaction );
            }
        };

        /** @brief 길드 요청 하나를 저장소 스레드에서 처리합니다. 읽기, 규칙 검사, 버전 조건 쓰기 순서로 진행하며 충돌이 나면 다시 시도합니다. 한 번 쓰고 버린다. */
        class GuildStoreJobs final
        {
        public:
            GuildStoreJobs( GuildRequest request, GuildSettings policy, ExperienceCurve levelCurve, const ILedgerPolicy& ledgerPolicy,
                            const IAccountNameIndex* pNameIndex )
                : _request{ std::move( request ) }
                , _serviceResult{}
                , _levelCurve{ std::move( levelCurve ) }
                , _policy{ std::move( policy ) }
                , _ledgerPolicy{ ledgerPolicy }
                , _pNameIndex{ pNameIndex }
                , _bGrantRemovalPending{ SW_FALSE }
            {
            }

            /** @brief 요청을 처리하고 결과를 넘깁니다. */
            GuildResult run( IServiceStoreConnection& connection )
            {
                runAttempts( connection );
                return std::move( _serviceResult );
            }

        private:
            void runAttempts( IServiceStoreConnection& connection )
            {
                // 판단에 쓴 레코드(내 멤버 역할 · 길드 · 대상의 길드)는 시도의 읽기 집합이 모두 커밋 조건으로 건다 — 강등 · 추방된 임원의 초대 · 공지 · 가입 정책이 읽기와 커밋 사이에 통과하지 않는다.
                // 떠나는 멤버가 받은 허용 한 쪽만 지운 시도는 처음부터 다시 돈다. 쪽마다 허용이 줄어 끝나며, 충돌 다시 하기 상한을 쓰지 않는다.
                ServiceStoreResult result = ServiceStoreResult::Ok;
                do
                {
                    _bGrantRemovalPending = SW_FALSE;
                    result                = ServiceCommitRunner::runStatus<ServiceStoreResult>( connection, "Guild.Request", [this]( ServiceCommitAttempt& attempt )
                    {
                        _serviceResult = GuildResult{};
                        return runOnce( attempt );
                    } );
                } while ( result == ServiceStoreResult::Ok && _bGrantRemovalPending == SW_TRUE );
                if ( result == ServiceStoreResult::Ok )
                {
                    collectMembers( connection );
                    return;
                }
                if ( result == ServiceStoreResult::Conflict )
                {
                    _serviceResult         = GuildResult{};
                    _serviceResult._result = SocialServiceResult::fail( OnlineError::kBusy );
                }
                else if ( _serviceResult._result == SocialResult::Ok )
                {
                    _serviceResult._result = SocialServiceResult::fail( OnlineError::kUnavailable );
                }
            }

            /** @brief 규칙 실패를 처리합니다. 결과를 적고 Invalid 를 반환하며 다시 시도하지 않습니다. */
            ServiceStoreResult fail( SocialServiceResult result )
            {
                _serviceResult._result = result;
                return ServiceStoreResult::Invalid;
            }

            /** @brief 계정의 길드를 읽습니다. 길드가 있으면 Ok, 없으면 NotFound, 저장소를 쓸 수 없으면 Unavailable 입니다. */
            static ServiceStoreResult readAccountGuild( IServiceStoreConnection& connection, AccountID accountID, uint64& outGuildID, ServiceRecord& outRecord )
            {
                outGuildID                    = 0;
                const ServiceStoreResult read = connection.readRecord( GuildLogic::getAccountGuildTable(), GuildAccountKey{ accountID }.view(), outRecord );
                if ( read != ServiceStoreResult::Ok )
                    return read == ServiceStoreResult::NotFound ? ServiceStoreResult::NotFound : ServiceStoreResult::Unavailable;
                return GuildLogic::getAccountGuildTable().decode( GuildAccountKey{ accountID }.view(), outRecord, outGuildID ) ? ServiceStoreResult::Ok : ServiceStoreResult::Unavailable;
            }

            ServiceStoreResult runOnce( ServiceCommitAttempt& connection )
            {
                ServiceRecord            selfGuildRecord;
                uint64                   guildID  = 0;
                const ServiceStoreResult selfRead = readAccountGuild( connection, _request._accountID, guildID, selfGuildRecord );
                if ( selfRead == ServiceStoreResult::Unavailable )
                    return ServiceStoreResult::Unavailable;
                const bool bSelfInGuild = selfRead == ServiceStoreResult::Ok;
                switch ( _request._operation )
                {
                    case GuildOperation::Create:
                    {
                        return bSelfInGuild ? fail( SocialResult::AlreadyInGuild ) : runCreate( connection );
                    }
                    case GuildOperation::Accept:
                    {
                        return bSelfInGuild ? fail( SocialResult::AlreadyInGuild ) : runAccept( connection );
                    }
                    case GuildOperation::Apply:
                    {
                        return bSelfInGuild ? fail( SocialResult::AlreadyInGuild ) : runApply( connection );
                    }
                    case GuildOperation::AddExperience:
                    {
                        return runAddExperience( connection );
                    }
                    case GuildOperation::Browse:
                    {
                        return runBrowse( connection, guildID );
                    }
                    case GuildOperation::Attach:
                    {
                        if ( bSelfInGuild == false )
                            return fail( SocialResult::NotInGuild );
                        _serviceResult._guildID    = guildID;
                        _serviceResult._attachedID = _request._accountID;
                        return ServiceStoreResult::Ok;
                    }
                    default:
                    {
                        return bSelfInGuild ? runInGuild( connection, guildID, selfGuildRecord ) : fail( SocialResult::NotInGuild );
                    }
                }
            }

            ServiceStoreResult runCreate( ServiceCommitAttempt& connection )
            {
                using Internal = GuildLogicInternal;
                if ( GuildLogic::isValidName( _request._text ) == false )
                    return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                ServiceRecord            nameRecord;
                ServiceRecord            sequenceRecord;
                const string             nameKey      = Internal::makeNameKey( _request._text );
                const ServiceStoreResult nameRead     = connection.readRecord( GuildLogic::getNameTable(), nameKey, nameRecord );
                const ServiceStoreResult sequenceRead = connection.readRecord( GuildLogic::getSequenceTable(), Internal::kSequenceKey, sequenceRecord );
                if ( nameRead == ServiceStoreResult::Ok )
                    return fail( SocialResult::GuildNameTaken );
                const bool bSequenceReadable = ServiceStoreResultInfo::isReadAnswered( sequenceRead );
                if ( nameRead != ServiceStoreResult::NotFound || bSequenceReadable == false )
                    return ServiceStoreResult::Unavailable;
                uint64 nextID = 1;
                if ( sequenceRead == ServiceStoreResult::Ok && GuildLogic::getSequenceTable().decode( Internal::kSequenceKey, sequenceRecord, nextID ) == false )
                    return ServiceStoreResult::Unavailable;
                GuildInfo info;
                info._guildID     = nextID;
                info._name        = _request._text;
                info._masterID    = _request._accountID;
                info._created     = _request._now;
                info._memberCount = 1;
                ServiceTransaction transaction;
                transaction.put( GuildLogic::getSequenceTable(), Internal::kSequenceKey, nextID + 1, sequenceRecord._version );
                transaction.put( GuildLogic::getGuildTable(), GuildKey{ nextID }.view(), Internal::encodeGuild( info ), ServiceRecord::kAbsentVersion );
                transaction.put( GuildLogic::getMemberTable(), GuildMemberKey{ nextID, _request._accountID }.view(), Internal::encodeMember( GuildRole::Master, _request._now ),
                                 ServiceRecord::kAbsentVersion );
                transaction.put( GuildLogic::getAccountGuildTable(), GuildAccountKey{ _request._accountID }.view(), nextID, ServiceRecord::kAbsentVersion );
                transaction.put( GuildLogic::getNameTable(), nameKey, nextID, ServiceRecord::kAbsentVersion );
                const ServiceStoreResult commitResult = connection.commit( transaction );
                if ( commitResult == ServiceStoreResult::Ok )
                {
                    _serviceResult._info     = std::move( info );
                    _serviceResult._guildID  = nextID;
                    _serviceResult._joinedID = _request._accountID;
                }
                return commitResult; // 이름이 그사이 선점됐으면 다시 읽어 GuildNameTaken 으로 끝낸다
            }

            /** @brief 공개 길드에 가입 신청을 냅니다. 죽은 신청을 지우고 살아 있는 신청이 상한이면 PendingLimit 입니다. */
            ServiceStoreResult runApply( ServiceCommitAttempt& connection )
            {
                using Internal = GuildLogicInternal;
                ServiceRecord guildRecord;
                GuildInfo     info;
                if ( Internal::readGuild( connection, _request._guildID, guildRecord, info ) == false )
                    return fail( SocialServiceResult::fail( OnlineError::kNotFound ) );
                if ( info._bOpenToApply == SW_FALSE )
                    return fail( SocialResult::GuildClosed );
                if ( info._memberCount >= _policy._maxMember )
                    return fail( SocialResult::GuildFull );
                const string prefix = GuildApplicationKey::makePrefix( _request._guildID );
                // 한 번에 지우는 죽은 신청 수 — 역색인까지 두 쓰기라 트랜잭션 상한에 맞춘다. 남은 것은 TTL 쓸기와 다음 신청이 지운다
                constexpr int32           kMaxDeadRemoval = ( ServiceTransaction::kMaxWriteCount - 4 ) / 2;
                const GuildApplicationKey selfKey{ _request._guildID, _request._accountID };
                int32                     liveCount = 0;
                int32                     deadCount = 0;
                ServiceTransaction        transaction;
                // 끝까지 센다 — 죽은 신청이 앞 쪽을 채우면 한 쪽만 읽은 수는 살아 있는 신청을 덜 세어 상한을 넘긴다
                const ServiceStoreResult listed =
                    ServiceRecordReader::visitAll( connection, GuildLogic::getApplicationTable(), prefix, Internal::kApplicationPageSize, [&]( const ServiceRecord& record )
                {
                    if ( record._key == selfKey.str() )
                        return true; // 다시 낸 신청은 아래 put 이 덮어쓴다
                    UnixMilliseconds applied;
                    UnixMilliseconds expires;
                    const bool       bLive = Internal::decodeApplication( record, applied, expires ) && _request._now < expires;
                    if ( bLive )
                    {
                        ++liveCount;
                    }
                    else if ( deadCount < kMaxDeadRemoval )
                    {
                        ++deadCount;
                        transaction.erase( GuildLogic::getApplicationTable(), record._key, record._version ); // 죽었거나 읽을 수 없는 신청이다
                        Internal::removeAccountApplication( transaction, record._key );
                    }
                    return liveCount < _policy._maxApplication; // 상한에 닿으면 더 볼 것이 없다
                } );
                if ( listed != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                if ( liveCount >= _policy._maxApplication )
                    return fail( SocialResult::PendingLimit );
                // 쓰기: 죽은 신청과 그 역색인 지우기(최대 2 × kMaxDeadRemoval) + 신청 + 역색인 + TTL 색인 줄 + 여유 하나(길드 · 신청 목록은 읽기 집합이 조건으로 건다 — 상한에 들지 않는다)
                static_assert( kMaxDeadRemoval * 2 + 4 <= ServiceTransaction::kMaxWriteCount, "runApply 의 트랜잭션이 쓰기 상한을 넘을 수 있다" );
                const UnixMilliseconds expires = _request._now + _policy._applicationLifetime;
                transaction.put( GuildLogic::getApplicationTable(), selfKey.view(), Internal::encodeApplication( _request._now, expires ) );
                // 해산한 길드 · 다시 오지 않는 신청자의 신청은 이 함수가 다시 돌지 않아 남는다 - TTL 색인 줄이 기간 뒤에 지운다. 다시 낸 신청은 새 줄이 맡는다
                transaction.put( GuildLogic::getApplicationExpiryTable(), ServiceTTLRule::makeTTLIndexKey( expires, selfKey.view() ), ServiceRecord::kAnyVersion );
                transaction.put( GuildLogic::getAccountApplicationTable(), GuildAccountApplicationKey{ _request._accountID, _request._guildID }.view() );
                return connection.commit( transaction );
            }

            /** @brief 서버 시스템이 길드 경험치를 늘립니다. 상한(`kMaxExperience`)을 넘지 않습니다. */
            ServiceStoreResult runAddExperience( ServiceCommitAttempt& connection )
            {
                using Internal = GuildLogicInternal;
                if ( _request._amount <= 0 )
                    return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                ServiceRecord guildRecord;
                GuildInfo     info;
                if ( Internal::readGuild( connection, _request._guildID, guildRecord, info ) == false )
                    return fail( SocialServiceResult::fail( OnlineError::kNotFound ) );
                const string guildKey = GuildKey{ _request._guildID }.str();
                info._experience      = Internal::addCapped( info._experience, _request._amount );
                ServiceTransaction transaction;
                transaction.put( GuildLogic::getGuildTable(), guildKey, Internal::encodeGuild( info ), guildRecord._version );
                const ServiceStoreResult commitResult = connection.commit( transaction );
                if ( commitResult == ServiceStoreResult::Ok )
                {
                    _serviceResult._guildID = _request._guildID;
                    _serviceResult._info    = std::move( info );
                }
                return commitResult;
            }

            ServiceStoreResult runAccept( ServiceCommitAttempt& connection )
            {
                using Internal = GuildLogicInternal;
                ServiceRecord        inviteRecord;
                ServiceRecord        guildRecord;
                UnixMilliseconds     expires;
                GuildInfo            info;
                const GuildInviteKey inviteKey{ _request._accountID, _request._guildID };
                const string         guildKey = GuildKey{ _request._guildID }.str();
                const bool           bInvited = connection.readRecord( GuildLogic::getInviteTable(), inviteKey.view(), inviteRecord ) == ServiceStoreResult::Ok &&
                                                Internal::decodeInviteExpiry( inviteRecord, expires );
                if ( bInvited == false )
                    return fail( SocialServiceResult::fail( OnlineError::kNotFound ) );
                if ( _request._now >= expires )
                    return fail( SocialResult::InviteExpired );
                if ( Internal::readGuild( connection, _request._guildID, guildRecord, info ) == false )
                    return fail( SocialServiceResult::fail( OnlineError::kNotFound ) ); // 해산된 길드이다
                if ( info._memberCount >= _policy._maxMember )
                    return fail( SocialResult::GuildFull );
                ++info._memberCount;
                ServiceTransaction transaction;
                transaction.put( GuildLogic::getGuildTable(), guildKey, Internal::encodeGuild( info ), guildRecord._version );
                Internal::stageJoin( transaction, _request._guildID, _request._accountID, _request._now );
                transaction.erase( GuildLogic::getInviteTable(), inviteKey.view(), inviteRecord._version );
                const ServiceStoreResult commitResult = connection.commit( transaction );
                if ( commitResult == ServiceStoreResult::Ok )
                {
                    _serviceResult._guildID  = _request._guildID;
                    _serviceResult._joinedID = _request._accountID;
                }
                return commitResult;
            }

            /** @brief "내 길드" 에 대한 요청입니다. 조회, 초대, 떠나기, 내보내기, 역할, 공지가 해당합니다. */
            ServiceStoreResult runInGuild( ServiceCommitAttempt& connection, uint64 guildID, const ServiceRecord& selfGuildRecord )
            {
                using Internal = GuildLogicInternal;
                ServiceRecord guildRecord;
                ServiceRecord selfMemberRecord;
                GuildInfo     info;
                GuildMember   selfMember;
                const string  guildKey = GuildKey{ guildID }.str();
                const bool    bReadOk  = Internal::readGuild( connection, guildID, guildRecord, info ) &&
                                         Internal::readMember( connection, guildID, _request._accountID, selfMemberRecord, selfMember );
                if ( bReadOk == false )
                    return ServiceStoreResult::Unavailable;
                _serviceResult._guildID = guildID;

                ServiceTransaction transaction;
                switch ( _request._operation )
                {
                    case GuildOperation::Get:
                    {
                        _serviceResult._info = std::move( info );
                        return ServiceStoreResult::Ok; // 멤버 목록은 collectMembers 가 채운다
                    }
                    case GuildOperation::Invite:
                    {
                        return runInvite( connection, guildID, selfMember );
                    }
                    case GuildOperation::Leave:
                    {
                        return runLeave( connection, guildID, info, guildRecord, selfMember, selfMemberRecord, selfGuildRecord );
                    }
                    case GuildOperation::Kick:
                    case GuildOperation::SetRole:
                    {
                        return runMemberChange( connection, guildID, info, guildRecord, selfMember, selfMemberRecord );
                    }
                    case GuildOperation::SetAnnouncement:
                    {
                        if ( selfMember._role < _policy._minAnnouncementRole )
                            return fail( SocialResult::NotAllowed );
                        if ( _request._text.size() > static_cast<size_t>( GuildLimit::kMaxAnnouncementSize ) )
                            return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                        info._announcement = _request._text;
                        transaction.put( GuildLogic::getGuildTable(), guildKey, Internal::encodeGuild( info ), guildRecord._version );
                        return connection.commit( transaction );
                    }
                    case GuildOperation::Deposit:
                    case GuildOperation::Withdraw:
                    {
                        return runStorageTransfer( connection, guildID, info, guildRecord, selfMember );
                    }
                    case GuildOperation::SetJoinPolicy:
                    {
                        if ( selfMember._role < _policy._minRecruitRole )
                            return fail( SocialResult::NotAllowed );
                        info._bOpenToApply = _request._bOpen == SW_TRUE ? SW_TRUE : SW_FALSE;
                        transaction.put( GuildLogic::getGuildTable(), guildKey, Internal::encodeGuild( info ), guildRecord._version );
                        return connection.commit( transaction );
                    }
                    case GuildOperation::ListApplications:
                    case GuildOperation::Approve:
                    case GuildOperation::Reject:
                    {
                        if ( selfMember._role < _policy._minRecruitRole )
                            return fail( SocialResult::NotAllowed );
                        return runApplication( connection, guildID, info, guildRecord );
                    }
                    case GuildOperation::ListStorage:
                    {
                        return runListStorage( connection, guildID );
                    }
                    case GuildOperation::GrantWithdrawal:
                    case GuildOperation::RevokeWithdrawal:
                    {
                        return runStorageGrant( connection, guildID );
                    }
                    case GuildOperation::ViewActivity:
                    case GuildOperation::CheckIn:
                    case GuildOperation::Donate:
                    case GuildOperation::ActivateBuff:
                    case GuildOperation::ClaimBase:
                    {
                        return runActivity( connection, info, guildRecord, selfMember._role );
                    }
                    default:
                    {
                        return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                    }
                }
            }

            /** @brief 모집 역할 이상이 다른 계정(id 또는 표시 이름)을 길드에 초대합니다. 다시 보내면 초대를 덮어씁니다. */
            ServiceStoreResult runInvite( ServiceCommitAttempt& connection, uint64 guildID, const GuildMember& selfMember )
            {
                using Internal = GuildLogicInternal;
                if ( selfMember._role < _policy._minRecruitRole )
                    return fail( SocialResult::NotAllowed );
                const bool bByName = _request._targetID == kInvalidAccountID;
                if ( bByName && _request._text.empty() )
                    return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                // 없는 계정 앞으로 쓴 초대는 탈퇴 정리가 돌 계정이 없어 TTL 쓸기까지 남고, 임원이 아무 id 로나 줄을 쌓을 수 있다. 읽기는 시도의 커밋 조건이 된다.
                AccountIdentity    target;
                ServiceStoreResult targetFound = ServiceStoreResult::NotFound;
                if ( _pNameIndex != nullptr )
                    targetFound = bByName ? _pNameIndex->readIdentityByDisplayName( connection, _request._text, target ) : _pNameIndex->readIdentity( connection, _request._targetID, target );
                if ( targetFound == ServiceStoreResult::NotFound )
                    return fail( SocialServiceResult::fail( OnlineError::kNotFound ) );
                if ( targetFound != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                const AccountID targetID = target._accountID;
                if ( targetID == _request._accountID )
                    return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                // 차단은 친구 신청과 같은 규칙이다(SocialCounts::decide). 내가 막은 상대는 YouBlocked, 나를 막은 상대에게는 쓰지도 알리지도 않고 성공처럼 답한다(막음을 드러내지 않는다).
                // 두 줄 모두 시도 연결로 읽어 커밋 조건이 된다.
                const AccountContactState contact = SocialLogic::readContact( connection, _request._accountID, targetID ).getState();
                if ( contact == AccountContactState::Unknown )
                    return ServiceStoreResult::Unavailable;
                if ( contact == AccountContactState::BlockedBySelf )
                    return fail( SocialResult::YouBlocked );
                uint64                   targetGuildID = 0;
                ServiceRecord            targetRecord;
                const ServiceStoreResult targetRead = readAccountGuild( connection, targetID, targetGuildID, targetRecord );
                if ( targetRead == ServiceStoreResult::Unavailable )
                    return ServiceStoreResult::Unavailable;
                if ( targetRead == ServiceStoreResult::Ok )
                    return fail( SocialResult::AlreadyInGuild );
                if ( contact == AccountContactState::BlockedByPeer )
                    return ServiceStoreResult::Ok; // 막지 않은 사람이 볼 수 있는 답(AlreadyInGuild)을 모두 지난 뒤라야 답으로 막음을 알아내지 못한다
                ServiceTransaction     transaction;
                const GuildInviteKey   inviteKey{ targetID, guildID };
                const UnixMilliseconds expires = _request._now + _policy._inviteLifetime;
                transaction.put( GuildLogic::getInviteTable(), inviteKey.view(), Internal::encodeInvite( _request._accountID, expires ) ); // 다시 보내면 덮어쓴다
                transaction.put( GuildLogic::getInviteExpiryTable(), ServiceTTLRule::makeTTLIndexKey( expires, inviteKey.view() ), ServiceRecord::kAnyVersion );
                _serviceResult._invitedID = targetID;
                return connection.commit( transaction );
            }

            /** @brief 길드를 떠납니다. 혼자 남은 길드장이 떠나면 길드를 해산하며, 공용 창고와 맡긴 사람별 몫이 모두 비어 있어야 합니다. 멤버가 떠나면 그의 몫을 돌려줍니다. */
            ServiceStoreResult runLeave( ServiceCommitAttempt& connection, uint64 guildID, GuildInfo& inoutInfo, const ServiceRecord& guildRecord, const GuildMember& selfMember,
                                         const ServiceRecord& selfMemberRecord, const ServiceRecord& selfGuildRecord )
            {
                using Internal = GuildLogicInternal;
                if ( selfMember._role == GuildRole::Master && inoutInfo._memberCount > 1 )
                    return fail( SocialResult::NotAllowed ); // 길드장을 넘기고 떠난다
                ServiceTransaction       transaction;
                ServiceTransaction       grantRemoval;
                const ServiceStoreResult staged = selfMember._role == GuildRole::Master ? stageDissolution( connection, guildID, transaction )
                                                                                        : stageMemberExit( connection, guildID, _request._accountID, transaction, grantRemoval );
                if ( staged != ServiceStoreResult::Ok )
                    return staged;
                transaction.erase( GuildLogic::getMemberTable(), GuildMemberKey{ guildID, _request._accountID }.view(), selfMemberRecord._version );
                transaction.erase( GuildLogic::getAccountGuildTable(), GuildAccountKey{ _request._accountID }.view(), selfGuildRecord._version );
                if ( selfMember._role == GuildRole::Master ) // 혼자 남은 길드장이면 길드를 해산한다
                {
                    transaction.erase( GuildLogic::getGuildTable(), GuildKey{ guildID }.view(), guildRecord._version );
                    transaction.erase( GuildLogic::getNameTable(), Internal::makeNameKey( inoutInfo._name ) );
                }
                else
                {
                    --inoutInfo._memberCount;
                    transaction.put( GuildLogic::getGuildTable(), GuildKey{ guildID }.view(), Internal::encodeGuild( inoutInfo ), guildRecord._version );
                }
                _serviceResult._leftID = _request._accountID;
                return commitMemberExit( connection, transaction, grantRemoval ); // 몫을 돌려주는 이동이 그사이 바뀐 잔액과 부딪히면 Conflict 로 다시 읽는다
            }

            /**
             * @brief 멤버가 나가는 @p transaction 에 그가 받은 허용 지우기 @p grantRemoval 를 붙여 커밋합니다.
             * @details 받은 허용은 멤버 수만큼의 맡긴 사람이 줄 수 있어 쓰기 상한(`ServiceTransaction::kMaxWriteCount`)을 넘을 수 있다. 넘으면 허용 한 쪽만 지우고
             *          요청을 처음부터 다시 돌린다(`_bGrantRemovalPending`). 그 쪽 커밋도 판단에 쓴 읽기를 조건으로 걸므로 나갈 수 없는 요청은 허용을 지우지 못한다.
             *          권한이 줄기만 하는 쓰기라 나가기와 한 트랜잭션이 아니어도 된다(계정 삭제의 `removeGrants` 와 같다).
             */
            ServiceStoreResult commitMemberExit( ServiceCommitAttempt& connection, ServiceTransaction& transaction, const ServiceTransaction& grantRemoval )
            {
                const vector<ServiceWrite>& listRemoval = grantRemoval.getWrites();
                const size_t                writeCount  = transaction.getWrites().size() + listRemoval.size();
                if ( writeCount <= static_cast<size_t>( ServiceTransaction::kMaxWriteCount ) )
                {
                    transaction.append( grantRemoval );
                    return connection.commit( transaction );
                }
                ServiceTransaction page;
                const size_t       pageCount = MathUtil::min( listRemoval.size(), static_cast<size_t>( ServiceTransaction::kMaxWriteCount ) );
                for ( size_t index = 0; index < pageCount; ++index )
                {
                    page.addWrite( listRemoval[index] );
                }
                const ServiceStoreResult committed = connection.commit( page );
                if ( committed == ServiceStoreResult::Ok )
                    _bGrantRemovalPending = SW_TRUE;
                return committed;
            }

            /**
             * @brief 해산 전 확인입니다. 공용 창고와 맡긴 사람별 몫이 모두 비어 있어야 하며, 빈 몫의 맡긴 사람 기록과 남은 꺼내기 허용을 @p inoutTransaction 에서 지웁니다.
             * @details 창고를 비운 뒤에 해산한다. 맡기기는 길드 레코드 버전을 올리므로 이 확인 뒤에 끼면 커밋이 충돌한다.
             *          맡긴 사람은 떠날 때 기록이 지워지므로 해산 때 남은 것은 혼자 남은 길드장의 것뿐이지만 기록 전체를 본다.
             */
            ServiceStoreResult stageDissolution( IServiceStoreConnection& connection, uint64 guildID, ServiceTransaction& inoutTransaction )
            {
                using Internal = GuildLogicInternal;
                vector<LedgerBalance> listBalance;
                if ( LedgerStore::listBalances( connection, Internal::makeStorageHolder( guildID ), listBalance ) != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                if ( listBalance.empty() == false )
                    return fail( SocialResult::StorageNotEmpty );
                // 맡긴 사람 기록을 끝까지 본다 — 뒤를 못 보고 해산하면 그 몫이 주인 없이 남는다
                ServiceStoreResult       stopped = ServiceStoreResult::Ok;
                const ServiceStoreResult listed  = ServiceRecordReader::visitAll( connection, GuildLogic::getDepositorTable(), GuildDepositorKey::makePrefix( guildID ), GuildLimit::kMaxMember,
                                                                                  [&]( const ServiceRecord& record )
                {
                    uint64     keyGuildID  = 0;
                    AccountID  depositorID = kInvalidAccountID;
                    const bool bShareRead  = GuildDepositorKey::tryParse( record._key, keyGuildID, depositorID ) &&
                                             LedgerStore::listBalances( connection, Internal::makeDepositorHolder( guildID, depositorID ), listBalance ) == ServiceStoreResult::Ok;
                    if ( bShareRead == false )
                        stopped = ServiceStoreResult::Unavailable;
                    else if ( listBalance.empty() == false )
                        stopped = fail( SocialResult::StorageNotEmpty ); // 맡긴 몫이 남았다 — 몫의 주인이 꺼낸 뒤에 해산한다
                    else
                        inoutTransaction.erase( GuildLogic::getDepositorTable(), record._key, record._version );
                    return stopped == ServiceStoreResult::Ok;
                } );
                if ( stopped != ServiceStoreResult::Ok )
                    return stopped;
                if ( listed != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                inoutTransaction.erase( GuildLogic::getActivityTable(), GuildKey{ guildID }.view() );           // 거점은 다음에 읽는 요청이 빈 거점으로 본다
                return stageGrantRemoval( connection, GuildGrantKey::makePrefix( guildID ), inoutTransaction ); // 떠난 맡긴 사람의 허용은 떠날 때 지웠으니 길드장의 것만 남지만 끝까지 지운다
            }

            /**
             * @brief 떠나거나 내보내지는 @p accountID 의 창고 정리를 붙입니다. 맡긴 몫을 돌려주는 쓰기는 @p inoutTransaction 에, 그가 받거나 준 꺼내기 허용 지우기는 @p outGrantRemoval 에 둡니다.
             * @details 허용을 남기면 다시 들어올 때 상대가 모르는 사이 권한이 살아난다 — 멤버 자격과 함께 끝낸다. 허용은 맡긴 적이 없어도 줄 수 있으므로 준 허용도 몫과 따로 지운다.
             *          받은 허용은 쓰기 상한을 넘을 수 있어 따로 모으고 `commitMemberExit` 가 커밋한다.
             */
            ServiceStoreResult stageMemberExit( IServiceStoreConnection& connection, uint64 guildID, AccountID accountID, ServiceTransaction& inoutTransaction,
                                                ServiceTransaction& outGrantRemoval )
            {
                const ServiceStoreResult received = stageReceivedGrantRemoval( connection, guildID, accountID, outGrantRemoval );
                if ( received != ServiceStoreResult::Ok )
                    return received;
                const ServiceStoreResult given = stageGrantRemoval( connection, GuildGrantKey::makePrefix( guildID, accountID ), outGrantRemoval );
                return given == ServiceStoreResult::Ok ? stageShareRefund( connection, guildID, accountID, inoutTransaction ) : given;
            }

            /**
             * @brief 길드에서 @p granteeID 가 받은 꺼내기 허용(`<길드>/<맡긴 사람>/<받는 계정>/<자산>` 중 받는 계정이 그인 것)을 모두 지우는 쓰기를 붙입니다.
             * @details 키가 맡긴 사람 순이라 길드의 허용 전체를 쪽으로 훑는다. 허용 수는 멤버 수 × `kMaxStorageGrant` 를 넘지 않는다(맡긴 사람은 떠날 때 자기가 준 허용을 지운다).
             */
            ServiceStoreResult stageReceivedGrantRemoval( IServiceStoreConnection& connection, uint64 guildID, AccountID granteeID, ServiceTransaction& inoutTransaction )
            {
                const ServiceStoreResult listed = ServiceRecordReader::visitAll( connection, GuildLogic::getGrantTable(), GuildGrantKey::makePrefix( guildID ), GuildLogicInternal::kGrantPageSize,
                                                                                 [&]( const ServiceRecord& record )
                {
                    uint64      keyGuildID  = 0;
                    AccountID   depositorID = kInvalidAccountID;
                    AccountID   grantee     = kInvalidAccountID;
                    string_view assetID;
                    const bool  bReceived = GuildGrantKey::tryParse( record._key, keyGuildID, depositorID, grantee, assetID ) && grantee == granteeID;
                    if ( bReceived )
                        inoutTransaction.erase( GuildLogic::getGrantTable(), record._key, record._version );
                    return true;
                } );
                return listed == ServiceStoreResult::Ok ? ServiceStoreResult::Ok : ServiceStoreResult::Unavailable;
            }

            /**
             * @brief 떠나거나 내보내지는 @p depositorID 의 몫을 그 계정으로 돌려주는 원장 이동과, 그의 맡긴 사람 기록을 지우는 쓰기를 @p inoutTransaction 에 붙입니다.
             * @details 몫이 남은 채 멤버가 아니게 되면 아무도 꺼낼 수 없으므로 같은 트랜잭션에서 돌려준다. 분개 키는 요청(떠나기 · 내보내기)의 멱등 키이며 몫이 있을 때만 필요하다.
             *          계정 상한을 넘으면 떠나기 · 내보내기가 `OnlineError::kCapExceeded` 로 멈춘다 — 재화를 버리지 않는다.
             */
            ServiceStoreResult stageShareRefund( IServiceStoreConnection& connection, uint64 guildID, AccountID depositorID, ServiceTransaction& inoutTransaction )
            {
                using Internal = GuildLogicInternal;
                ServiceRecord            depositorRecord;
                const GuildDepositorKey  depositorKey{ guildID, depositorID };
                const ServiceStoreResult read = connection.readRecord( GuildLogic::getDepositorTable(), depositorKey.view(), depositorRecord );
                if ( read == ServiceStoreResult::NotFound )
                    return ServiceStoreResult::Ok; // 이전 불가 자산을 맡긴 적이 없다
                if ( read != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                const LedgerHolder    share = Internal::makeDepositorHolder( guildID, depositorID );
                vector<LedgerBalance> listBalance;
                if ( LedgerStore::listBalances( connection, share, listBalance ) != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                if ( listBalance.empty() == false )
                {
                    if ( LedgerJournalKey::isValid( _request._journalKey ) == false )
                        return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                    LedgerTransferRequest transfer{ _ledgerPolicy };
                    for ( const LedgerBalance& balance : listBalance ) // 자산 종류는 맡기기가 `kMaxDepositorAsset`(다리 상한) 안으로 막는다
                    {
                        transfer.addPosting( share, LedgerHolder::makeAccount( depositorID ), balance._assetID, balance._amount );
                    }
                    transfer._journalKey = _request._journalKey;
                    transfer._reason     = Internal::kRefundReason;
                    transfer.setPlayerInstigator( _request._accountID, _request._now );
                    LedgerTransferResult transferResult;
                    const LedgerResult   staged = LedgerStore::stageTransfer( connection, transfer, inoutTransaction, transferResult );
                    if ( staged != LedgerResult::Ok )
                        return failLedger( staged );
                    if ( transferResult._bReplayed == SW_FALSE )
                        transferResult.appendAccountChanges( _serviceResult._listBalanceChange ); // 커밋이 지면 시도가 결과를 비운다
                }
                inoutTransaction.erase( GuildLogic::getDepositorTable(), depositorKey.view(), depositorRecord._version );
                return ServiceStoreResult::Ok;
            }

            /** @brief 키가 @p prefix 로 시작하는 꺼내기 허용을 끝까지 읽어 모두 지우는 쓰기를 붙입니다. 한 쪽만 지우면 남은 허용이 다시 들어온 멤버에게 살아난다. */
            static ServiceStoreResult stageGrantRemoval( IServiceStoreConnection& connection, const string& prefix, ServiceTransaction& inoutTransaction )
            {
                const ServiceStoreResult listed =
                    ServiceRecordReader::visitAll( connection, GuildLogic::getGrantTable(), prefix, GuildLimit::kMaxStorageGrant, [&]( const ServiceRecord& record )
                {
                    inoutTransaction.erase( GuildLogic::getGrantTable(), record._key, record._version );
                    return true;
                } );
                return listed == ServiceStoreResult::Ok ? ServiceStoreResult::Ok : ServiceStoreResult::Unavailable;
            }

            /**
             * @brief 길드 창고의 품목 한 쪽(공용 창고, 그다음 맡긴 사람 id 순 몫, 그 안은 자산 id 순)을 요청의 커서 다음부터 결과에 담습니다.
             * @details 키셋 쪽 읽기다 — 쪽 크기는 클라이언트가 정하고 서버가 `GuildLimit::kMaxStoragePage` 로 자른다(입력 검증). 쪽이 가득 차면 마지막 품목이 다음 커서다.
             *          커서는 클라이언트 값이지만 길드는 요청한 계정의 것이라 다른 길드의 보유자를 가리킬 수 없다.
             */
            ServiceStoreResult runListStorage( ServiceCommitAttempt& connection, uint64 guildID )
            {
                using Internal                              = GuildLogicInternal;
                const GuildStorageCursor&     cursor        = _request._storageCursor;
                const optional<LedgerAssetID> cursorAssetID = cursor.isEnd() ? optional<LedgerAssetID>{} : optional<LedgerAssetID>{ cursor._assetID };
                const bool                    bInvalidPage  = _request._storageMaxCount < 1 || ( cursor.isEnd() && cursor._depositorID != kInvalidAccountID );
                if ( bInvalidPage )
                    return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                const int32 maxCount = MathUtil::min( _request._storageMaxCount, GuildLimit::kMaxStoragePage );

                // 커서가 든 보유자(처음이면 공용 창고)의 남은 품목부터 읽는다.
                const LedgerHolder firstHolder = cursor._depositorID == kInvalidAccountID ? Internal::makeStorageHolder( guildID )
                                                                                          : Internal::makeDepositorHolder( guildID, cursor._depositorID );
                if ( appendStoragePage( connection, firstHolder, cursor._depositorID, cursorAssetID, maxCount ) != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                const string prefix    = GuildDepositorKey::makePrefix( guildID );
                string       recordKey = cursor._depositorID == kInvalidAccountID ? string() : GuildDepositorKey{ guildID, cursor._depositorID }.str();
                while ( static_cast<int32>( _serviceResult._listStorage.size() ) < maxCount )
                {
                    vector<ServiceRecord>   listDepositorRecord;
                    const ServiceRecordPage page = ServiceRecordReader::readPage( connection, GuildLogic::getDepositorTable(), prefix, recordKey, maxCount, SortOrder::Ascending, listDepositorRecord );
                    if ( page.isOk() == false )
                        return ServiceStoreResult::Unavailable;
                    for ( const ServiceRecord& record : listDepositorRecord )
                    {
                        uint64    keyGuildID  = 0;
                        AccountID depositorID = kInvalidAccountID;
                        if ( GuildDepositorKey::tryParse( record._key, keyGuildID, depositorID ) == false )
                            return ServiceStoreResult::Unavailable;
                        if ( appendStoragePage( connection, Internal::makeDepositorHolder( guildID, depositorID ), depositorID, nullopt, maxCount ) != ServiceStoreResult::Ok )
                            return ServiceStoreResult::Unavailable;
                        if ( static_cast<int32>( _serviceResult._listStorage.size() ) == maxCount )
                            break;
                    }
                    if ( page.hasMore() == false )
                        break;
                    recordKey = page._nextCursor;
                }
                if ( static_cast<int32>( _serviceResult._listStorage.size() ) == maxCount )
                {
                    const GuildStorageItem& last      = _serviceResult._listStorage.back();
                    _serviceResult._storageNextCursor = GuildStorageCursor{ last._assetID, last._depositorID };
                }
                return cursor.isEnd() ? appendOwnGrants( connection, guildID ) : ServiceStoreResult::Ok;
            }

            /** @brief 요청한 계정이 준 꺼내기 허용을 결과에 담습니다. */
            ServiceStoreResult appendOwnGrants( IServiceStoreConnection& connection, uint64 guildID )
            {
                vector<ServiceRecord> listRecord;
                const string          prefix = GuildGrantKey::makePrefix( guildID, _request._accountID );
                if ( ServiceRecordReader::readPage( connection, GuildLogic::getGrantTable(), prefix, "", GuildLimit::kMaxStorageGrant, SortOrder::Ascending, listRecord )._result != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                for ( const ServiceRecord& record : listRecord )
                {
                    uint64                        keyGuildID  = 0;
                    AccountID                     depositorID = kInvalidAccountID;
                    AccountID                     granteeID   = kInvalidAccountID;
                    string_view                   assetID;
                    int64                         remaining = 0;
                    const bool                    bRead     = GuildGrantKey::tryParse( record._key, keyGuildID, depositorID, granteeID, assetID ) && GuildLogicInternal::decodeGrant( record, remaining );
                    const optional<LedgerAssetID> parsed    = bRead ? LedgerAssetID::tryParse( assetID ) : nullopt;
                    if ( parsed.has_value() )
                        _serviceResult._listGrant.push_back( GuildStorageGrant{ granteeID, *parsed, remaining } );
                }
                return ServiceStoreResult::Ok;
            }

            /** @brief 보유자 @p holder 의 잔액을 @p afterAssetID 다음부터 쪽이 찰 때까지(@p maxCount) 창고 품목으로 결과에 붙입니다. */
            ServiceStoreResult appendStoragePage( IServiceStoreConnection& connection, const LedgerHolder& holder, AccountID depositorID, const optional<LedgerAssetID>& afterAssetID, int32 maxCount )
            {
                const int32 remaining = maxCount - static_cast<int32>( _serviceResult._listStorage.size() );
                if ( remaining <= 0 )
                    return ServiceStoreResult::Ok;
                vector<LedgerBalance>    listBalance;
                const ServiceStoreResult listed = LedgerStore::listBalancePage( connection, holder, afterAssetID, remaining, listBalance );
                if ( listed != ServiceStoreResult::Ok )
                    return listed;
                for ( LedgerBalance& balance : listBalance )
                {
                    _serviceResult._listStorage.push_back( GuildStorageItem{ std::move( balance._assetID ), balance._amount, depositorID } );
                }
                return ServiceStoreResult::Ok;
            }

            /** @brief 임원의 신청 처리입니다. 목록, 받아들이기(수락과 같은 쓰기), 지우기가 해당합니다. */
            ServiceStoreResult runApplication( ServiceCommitAttempt& connection, uint64 guildID, GuildInfo& inoutInfo, const ServiceRecord& guildRecord )
            {
                using Internal = GuildLogicInternal;
                if ( _request._operation == GuildOperation::ListApplications )
                {
                    const string prefix = GuildApplicationKey::makePrefix( guildID );
                    // 죽은 신청을 건너뛰며 끝까지 읽는다 — 한 쪽만 읽으면 죽은 신청이 앞을 채워 살아 있는 신청이 빠진다(살아 있는 수는 신청이 상한으로 막는다)
                    const ServiceStoreResult listed =
                        ServiceRecordReader::visitAll( connection, GuildLogic::getApplicationTable(), prefix, Internal::kApplicationPageSize, [&]( const ServiceRecord& record )
                    {
                        GuildApplication application;
                        UnixMilliseconds expires;
                        uint64           keyGuildID = 0;
                        const bool       bLive      = Internal::decodeApplication( record, application._applied, expires ) && _request._now < expires &&
                                                      GuildApplicationKey::tryParse( record._key, keyGuildID, application._accountID );
                        if ( bLive )
                            _serviceResult._listApplication.push_back( application );
                        return _serviceResult._listApplication.size() < static_cast<size_t>( GuildLimit::kMaxApplication );
                    } );
                    return listed == ServiceStoreResult::Ok ? ServiceStoreResult::Ok : ServiceStoreResult::Unavailable;
                }
                ServiceRecord             applicationRecord;
                UnixMilliseconds          applied;
                UnixMilliseconds          expires;
                const GuildApplicationKey applicationKey{ guildID, _request._targetID };
                const bool                bApplicationRead = connection.readRecord( GuildLogic::getApplicationTable(), applicationKey.view(), applicationRecord ) == ServiceStoreResult::Ok &&
                                                             Internal::decodeApplication( applicationRecord, applied, expires );
                if ( bApplicationRead == false )
                    return fail( SocialServiceResult::fail( OnlineError::kNotFound ) );
                ServiceTransaction transaction;
                transaction.erase( GuildLogic::getApplicationTable(), applicationKey.view(), applicationRecord._version );
                transaction.erase( GuildLogic::getAccountApplicationTable(), GuildAccountApplicationKey{ _request._targetID, guildID }.view() );
                if ( _request._operation == GuildOperation::Reject )
                    return connection.commit( transaction );
                if ( _request._now >= expires )
                    return fail( SocialResult::InviteExpired );
                uint64                   targetGuildID = 0;
                ServiceRecord            targetRecord;
                const ServiceStoreResult targetRead = readAccountGuild( connection, _request._targetID, targetGuildID, targetRecord );
                if ( targetRead == ServiceStoreResult::Unavailable )
                    return ServiceStoreResult::Unavailable;
                if ( targetRead == ServiceStoreResult::Ok )
                    return fail( SocialResult::AlreadyInGuild ); // 그사이 다른 길드에 들어갔다
                if ( inoutInfo._memberCount >= _policy._maxMember )
                    return fail( SocialResult::GuildFull );
                ++inoutInfo._memberCount;
                const string guildKey = GuildKey{ guildID }.str();
                transaction.put( GuildLogic::getGuildTable(), guildKey, Internal::encodeGuild( inoutInfo ), guildRecord._version );
                Internal::stageJoin( transaction, guildID, _request._targetID, _request._now );
                const ServiceStoreResult commitResult = connection.commit( transaction );
                if ( commitResult == ServiceStoreResult::Ok )
                    _serviceResult._joinedID = _request._targetID;
                return commitResult;
            }

            /** @brief 내보내기와 역할 바꾸기(길드장 넘기기 포함)입니다. */
            ServiceStoreResult runMemberChange( ServiceCommitAttempt& connection, uint64 guildID, GuildInfo& inoutInfo, const ServiceRecord& guildRecord,
                                                const GuildMember& selfMember, const ServiceRecord& selfMemberRecord )
            {
                using Internal = GuildLogicInternal;
                ServiceRecord        targetMemberRecord;
                GuildMember          targetMember;
                const GuildMemberKey targetMemberKey{ guildID, _request._targetID };
                const string         guildKey  = GuildKey{ guildID }.str();
                const bool           bTargetOk = _request._targetID != _request._accountID &&
                                                 Internal::readMember( connection, guildID, _request._targetID, targetMemberRecord, targetMember );
                if ( bTargetOk == false )
                    return fail( SocialServiceResult::fail( OnlineError::kNotFound ) );
                ServiceTransaction transaction;
                if ( _request._operation == GuildOperation::Kick )
                {
                    ServiceTransaction grantRemoval;
                    if ( selfMember._role <= targetMember._role )
                        return fail( SocialResult::NotAllowed );
                    ServiceRecord            targetGuildRecord;
                    uint64                   targetGuildID = 0;
                    const ServiceStoreResult targetRead    = readAccountGuild( connection, _request._targetID, targetGuildID, targetGuildRecord );
                    if ( targetRead == ServiceStoreResult::Unavailable )
                        return ServiceStoreResult::Unavailable;
                    const ServiceStoreResult refunded = stageMemberExit( connection, guildID, _request._targetID, transaction, grantRemoval );
                    if ( refunded != ServiceStoreResult::Ok )
                        return refunded;
                    --inoutInfo._memberCount;
                    transaction.erase( GuildLogic::getMemberTable(), targetMemberKey.view(), targetMemberRecord._version );
                    transaction.erase( GuildLogic::getAccountGuildTable(), GuildAccountKey{ _request._targetID }.view(), targetGuildRecord._version );
                    transaction.put( GuildLogic::getGuildTable(), guildKey, Internal::encodeGuild( inoutInfo ), guildRecord._version );
                    _serviceResult._leftID = _request._targetID;
                    return commitMemberExit( connection, transaction, grantRemoval );
                }
                if ( selfMember._role != GuildRole::Master )
                    return fail( SocialResult::NotAllowed );
                if ( _request._role >= GuildRole::Count ) // 와이어에서 온 값이다. 그대로 쓰면 그 멤버 레코드를 다시 읽지 못한다
                    return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                transaction.put( GuildLogic::getMemberTable(), targetMemberKey.view(), Internal::encodeMember( _request._role, targetMember._joined ), targetMemberRecord._version );
                if ( _request._role == GuildRole::Master ) // 길드장을 넘기면 나는 임원이 된다
                {
                    transaction.put( GuildLogic::getMemberTable(), GuildMemberKey{ guildID, _request._accountID }.view(),
                                     Internal::encodeMember( GuildRole::Officer, selfMember._joined ), selfMemberRecord._version );
                    inoutInfo._masterID = _request._targetID;
                    transaction.put( GuildLogic::getGuildTable(), guildKey, Internal::encodeGuild( inoutInfo ), guildRecord._version );
                }
                return connection.commit( transaction );
            }

            /** @brief 원장 결과를 규칙 실패나 저장소 결과로 바꿉니다. 충돌은 다시 읽어 다시 하도록 Conflict 를 반환합니다. */
            ServiceStoreResult failLedger( LedgerResult result )
            {
                if ( result == LedgerResult::Conflict )
                    return ServiceStoreResult::Conflict;
                if ( result == LedgerResult::Unavailable )
                    return ServiceStoreResult::Unavailable;
                return fail( LedgerStore::toRequestResult<SocialResult>( result ) );
            }

            /**
             * @brief 맡기기와 꺼내기입니다. 원장 이동을 멤버 레코드 버전 조건과 한 트랜잭션에 붙여 커밋합니다.
             * @details 이전 불가 자산(유료 재화)은 맡긴 사람별 보유자에 든다 — 공용 창고에 섞이면 다른 임원이 꺼내 계정 사이로 옮겨진다. 맡긴 당사자가 허용한 권한 안에서만
             *          다른 계정으로 간다(사용자 결정 2026-11-12, 감사 O-10). 원장 정책은 필수다(`GuildLogic::initialize`).
             */
            ServiceStoreResult runStorageTransfer( ServiceCommitAttempt& connection, uint64 guildID, const GuildInfo& info, const ServiceRecord& guildRecord, const GuildMember& selfMember )
            {
                using Internal      = GuildLogicInternal;
                const bool bDeposit = _request._operation == GuildOperation::Deposit;
                const bool bValid   = _request._assetID.isValidAmount( _request._amount ) &&
                                      LedgerJournalKey::isValid( _request._journalKey );
                if ( bValid == false )
                    return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                const bool bShare = _ledgerPolicy.isTransferable( _request._assetID.getText() ) == false;
                // 맡기기의 몫 주인은 서버가 정하고(요청한 사람), 꺼내기는 어느 몫인지 요청이 적는다 — 자산 성격과 어긋나면 규칙 밖이다
                const bool bDepositorOk = bDeposit ? _request._depositorID == kInvalidAccountID : ( _request._depositorID != kInvalidAccountID ) == bShare;
                if ( bDepositorOk == false )
                    return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                const AccountID    depositorID = bDeposit ? _request._accountID : _request._depositorID;
                const LedgerHolder storage     = bShare ? Internal::makeDepositorHolder( guildID, depositorID ) : Internal::makeStorageHolder( guildID );
                const LedgerHolder account     = LedgerHolder::makeAccount( _request._accountID );

                ServiceTransaction transaction;
                if ( bDeposit == false )
                {
                    const ServiceStoreResult allowed = stageWithdrawalRight( connection, guildID, selfMember, bShare, transaction );
                    if ( allowed != ServiceStoreResult::Ok )
                        return allowed;
                }
                else if ( bShare )
                {
                    vector<LedgerBalance> listBalance;
                    if ( LedgerStore::listBalances( connection, storage, listBalance ) != ServiceStoreResult::Ok )
                        return ServiceStoreResult::Unavailable;
                    if ( LedgerStore::hasRoomForAsset( listBalance, _request._assetID, GuildLimit::kMaxDepositorAsset ) == false )
                        return fail( SocialResult::StorageLimit ); // 떠날 때 몫 전체를 이동 하나(다리 상한)로 돌려준다
                    transaction.put( GuildLogic::getDepositorTable(), GuildDepositorKey{ guildID, depositorID }.view(), depositorID );
                }

                LedgerTransferRequest transfer{ _ledgerPolicy };
                transfer.addPosting( bDeposit ? account : storage, bDeposit ? storage : account, _request._assetID, _request._amount );
                transfer._journalKey = _request._journalKey;
                transfer._reason     = bDeposit ? Internal::kDepositReason : Internal::kWithdrawReason;
                transfer.setPlayerInstigator( _request._accountID, _request._now );

                if ( bDeposit ) // 길드 레코드 버전을 올려 해산의 "창고가 비었다" 확인과 겹치지 않게 한다. 맡기기끼리도 줄을 세워 몫의 자산 종류 상한을 지킨다
                    transaction.put( GuildLogic::getGuildTable(), GuildKey{ guildID }.view(), Internal::encodeGuild( info ), guildRecord._version );
                LedgerTransferResult transferResult;
                const LedgerResult   staged = LedgerStore::stageTransfer( connection, transfer, transaction, transferResult );
                if ( staged != LedgerResult::Ok )
                    return failLedger( staged );
                if ( transferResult._bReplayed == SW_FALSE )
                {
                    const LedgerResult committed = LedgerStore::commitTransfer( connection, transaction, transfer, transferResult );
                    if ( committed != LedgerResult::Ok )
                        return committed == LedgerResult::Conflict ? ServiceStoreResult::Conflict : ServiceStoreResult::Unavailable;
                    transferResult.appendAccountChanges( _serviceResult._listBalanceChange ); // 다시 온 요청의 잔액은 그때 값이라 알리지 않는다
                }
                const AccountID                            itemDepositorID = bShare ? depositorID : kInvalidAccountID;
                const LedgerTransferResult::HolderBalance* pStorageBalance =
                    VectorUtil::findBy<&LedgerTransferResult::HolderBalance::_holder>( transferResult._listHolderBalance, storage );
                if ( pStorageBalance != nullptr )
                {
                    _serviceResult._listStorage.push_back( GuildStorageItem{ pStorageBalance->_balance._assetID, pStorageBalance->_balance._amount, itemDepositorID } );
                    return ServiceStoreResult::Ok;
                }
                LedgerBalance balance; // 다시 온 요청이면 이동 뒤 잔액이 없을 수 있어 지금 잔액을 읽는다
                if ( LedgerStore::readBalance( connection, storage, _request._assetID, balance ) == ServiceStoreResult::Ok )
                    _serviceResult._listStorage.push_back( GuildStorageItem{ _request._assetID, balance._amount, itemDepositorID } );
                return ServiceStoreResult::Ok;
            }

            /**
             * @brief 꺼내기 권한을 봅니다. 공용 창고는 `_minStorageRole` 이상, 맡긴 사람별 몫은 본인이거나 그가 준 허용의 남은 한도 안일 때만이며, 허용을 쓰면 한도를 줄이는 쓰기를
             *        @p inoutTransaction 에 붙입니다(원장 이동과 같은 트랜잭션 — 그사이 회수 · 다른 꺼내기가 끼면 버전 충돌로 다시 읽는다).
             * @details 권한이 없어도 같은 분개 키의 이동이 이미 적용돼 있으면 통과시켜 원장이 처음 결과를 돌려주게 한다 — 한도를 다 쓴 뒤 다시 온 요청도 같은 답을 받는다.
             *          분개 키는 요청한 계정 범위(`makeAccountScope`)라 다른 계정이 만들 수 없다.
             */
            ServiceStoreResult stageWithdrawalRight( IServiceStoreConnection& connection, uint64 guildID, const GuildMember& selfMember, bool bShare,
                                                     ServiceTransaction& inoutTransaction )
            {
                using Internal = GuildLogicInternal;
                bool bAllowed  = bShare ? _request._depositorID == _request._accountID : selfMember._role >= _policy._minStorageRole;
                if ( bShare && bAllowed == false )
                {
                    ServiceRecord            grantRecord;
                    int64                    remaining = 0;
                    const GuildGrantKey      recordKey{ guildID, _request._depositorID, _request._accountID, _request._assetID.getText() };
                    const ServiceStoreResult read = connection.readRecord( GuildLogic::getGrantTable(), recordKey.view(), grantRecord );
                    if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
                        return ServiceStoreResult::Unavailable;
                    bAllowed = read == ServiceStoreResult::Ok && Internal::decodeGrant( grantRecord, remaining ) && _request._amount <= remaining;
                    if ( bAllowed )
                        inoutTransaction.put( GuildLogic::getGrantTable(), recordKey.view(), Internal::encodeGrant( remaining - _request._amount ), grantRecord._version );
                }
                if ( bAllowed )
                    return ServiceStoreResult::Ok;
                LedgerJournalEntry       entry;
                const ServiceStoreResult found = LedgerStore::findJournal( connection, _request._journalKey, entry );
                if ( found == ServiceStoreResult::NotFound )
                    return fail( SocialResult::NotAllowed );
                return found == ServiceStoreResult::Ok ? ServiceStoreResult::Ok : ServiceStoreResult::Unavailable;
            }

            /**
             * @brief 맡긴 사람이 자기 몫의 꺼내기 허용을 주거나(받는 계정 · 자산 · 한도, 한도는 덮어쓴다) 거둡니다. 맡긴 사람 본인만 하므로 키의 맡긴 사람은 요청한 계정입니다.
             * @details 허용은 이전 불가 자산에만 뜻이 있다(공용 창고는 임원 권한이 정한다). 받는 계정은 지금 멤버여야 한다.
             *          WoW 길드 은행의 출금 한도처럼 한도는 쌓지 않고 덮어쓰며, 꺼낼 때 쓴 만큼 줄어든다.
             *          부여 · 회수는 멱등 기록(`ServiceIdempotency`, 원장 보존 기간 뒤 · 맡긴 사람 탈퇴 때 지운다)을 같은 트랜잭션에 남긴다 — 같은 키의 재전송은 상태를 바꾸지 않고 Ok 만 돌려주므로,
             *          쓴 만큼 줄어든 한도가 되돌아가거나 회수 뒤 늦게 다시 온 부여가 허용을 되살리지 않는다(Stripe Idempotency-Key 와 같다).
             */
            ServiceStoreResult runStorageGrant( ServiceCommitAttempt& connection, uint64 guildID )
            {
                using Internal    = GuildLogicInternal;
                const bool bGrant = _request._operation == GuildOperation::GrantWithdrawal;
                const bool bValid = _request._assetID.isEmpty() == false && _request._idempotencyKey.isValid() && _request._targetID != kInvalidAccountID &&
                                    _request._targetID != _request._accountID && ( bGrant == false || ( 0 < _request._amount && _request._amount <= LedgerConstant::kMaxAmount ) );
                if ( bValid == false )
                    return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                if ( _ledgerPolicy.isTransferable( _request._assetID.getText() ) )
                    return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) ); // 공용 창고 자산에는 맡긴 사람별 허용이 없다
                vector<uint8>            listReply;
                const ServiceStoreResult found = ServiceIdempotency::findReply( connection, makeGrantRequest( guildID ), listReply );
                if ( found == ServiceStoreResult::Ok )
                    return ServiceStoreResult::Ok; // 이미 적용한 요청이다(기록은 성공만 남는다)
                if ( found == ServiceStoreResult::Invalid )
                    return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) ); // 같은 키로 다른 상대 · 자산 · 한도를 보냈다
                if ( found != ServiceStoreResult::NotFound )
                    return ServiceStoreResult::Unavailable;
                ServiceRecord            grantRecord;
                const GuildGrantKey      recordKey{ guildID, _request._accountID, _request._targetID, _request._assetID.getText() };
                const ServiceStoreResult grantRead = connection.readRecord( GuildLogic::getGrantTable(), recordKey.view(), grantRecord );
                if ( ServiceStoreResultInfo::isReadAnswered( grantRead ) == false )
                    return ServiceStoreResult::Unavailable;
                const bool         bExists = grantRead == ServiceStoreResult::Ok;
                ServiceTransaction transaction;
                if ( bGrant == false )
                {
                    if ( bExists ) // 이미 없어도 기록은 남긴다 — 회수의 재전송도 같은 답이다
                        transaction.erase( GuildLogic::getGrantTable(), recordKey.view(), grantRecord._version );
                    return changeGrant( connection, transaction, guildID );
                }
                ServiceRecord targetMemberRecord;
                GuildMember   targetMember;
                if ( Internal::readMember( connection, guildID, _request._targetID, targetMemberRecord, targetMember ) == false )
                    return fail( SocialServiceResult::fail( OnlineError::kNotFound ) );
                if ( bExists == false )
                {
                    vector<ServiceRecord> listGrantRecord;
                    const string          prefix = GuildGrantKey::makePrefix( guildID, _request._accountID );
                    if ( ServiceRecordReader::readPage( connection, GuildLogic::getGrantTable(), prefix, "", GuildLimit::kMaxStorageGrant, SortOrder::Ascending, listGrantRecord )._result != ServiceStoreResult::Ok )
                        return ServiceStoreResult::Unavailable;
                    if ( listGrantRecord.size() >= static_cast<size_t>( _policy._maxStorageGrant ) )
                        return fail( SocialResult::StorageLimit ); // 쓰지 않는 허용을 거둔 뒤에 준다
                }
                transaction.put( GuildLogic::getGrantTable(), recordKey.view(), Internal::encodeGrant( _request._amount ), bExists ? grantRecord._version : ServiceRecord::kAbsentVersion );
                return changeGrant( connection, transaction, guildID );
            }

            /** @brief 허용 부여 · 회수 요청의 멱등 기록 칸입니다. 지문이 상대 · 자산 · 한도를 담아 같은 키의 다른 요청을 가린다. */
            ServiceIdempotency::IdempotentRequest makeGrantRequest( uint64 guildID ) const
            {
                const uint64 requestHash =
                    Hasher{}.add( _request._operation ).add( guildID ).add( _request._targetID ).add( _request._assetID.getText(), TextCase::Exact ).add( _request._amount ).finish();
                return ServiceIdempotency::IdempotentRequest{ _request._accountID, GuildLogicInternal::kGrantScope, _request._idempotencyKey, requestHash };
            }

            /** @brief 허용 부여 · 회수를 커밋합니다. 적용됐는지 모르는 실패(Unavailable)는 멱등 기록이 있으면 적용된 것으로 봅니다. */
            ServiceStoreResult changeGrant( ServiceCommitAttempt& attempt, ServiceTransaction& inoutTransaction, uint64 guildID ) const
            {
                return ServiceIdempotency::commit( attempt, inoutTransaction, makeGrantRequest( guildID ), _request._now, vector<uint8>{ static_cast<uint8>( SocialResult::Ok ) } );
            }

            /** @brief 가입 신청을 받는 길드와 내가 받은 살아 있는 초대입니다. 길드가 없는 계정도 씁니다. */
            ServiceStoreResult runBrowse( IServiceStoreConnection& connection, uint64 myGuildID )
            {
                using Internal        = GuildLogicInternal;
                GuildBrowseInfo& view = _serviceResult._browse;
                view._myGuildID       = myGuildID;
                vector<ServiceRecord> listRecord;
                // shortcut: 첫 쪽만 본다. 길드가 `kMaxListPage` 를 넘으면 공개 길드 색인과 검색을 둔다
                if ( ServiceRecordReader::readPage( connection, GuildLogic::getGuildTable(), "", "", OnlineLimit::kMaxListPage, SortOrder::Ascending, listRecord )._result != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                for ( const ServiceRecord& record : listRecord )
                {
                    uint64    guildID = 0;
                    GuildInfo info;
                    if ( view._listOpen.size() >= static_cast<size_t>( GuildLimit::kMaxBrowse ) )
                        break;
                    const bool bDecoded = GuildKey::tryParse( record._key, guildID ) && Internal::decodeGuild( record, guildID, info );
                    if ( bDecoded && info._bOpenToApply == SW_TRUE )
                        view._listOpen.push_back( GuildListEntry{ info._name, guildID, info._memberCount } );
                }
                const string prefix = GuildInviteKey::makePrefix( _request._accountID );
                if ( ServiceRecordReader::readPage( connection, GuildLogic::getInviteTable(), prefix, "", GuildLimit::kMaxBrowse, SortOrder::Ascending, listRecord )._result != ServiceStoreResult::Ok )
                    return ServiceStoreResult::Unavailable;
                for ( const ServiceRecord& record : listRecord )
                {
                    uint64           accountID = 0;
                    uint64           guildID   = 0;
                    UnixMilliseconds expires;
                    ServiceRecord    guildRecord;
                    GuildInfo        info;
                    const bool       bLive = GuildInviteKey::tryParse( record._key, accountID, guildID ) && Internal::decodeInviteExpiry( record, expires ) && _request._now < expires;
                    if ( bLive && Internal::readGuild( connection, guildID, guildRecord, info ) )
                        view._listInvite.push_back( GuildListEntry{ info._name, guildID, info._memberCount } );
                }
                return ServiceStoreResult::Ok;
            }

            /**
             * @brief 길드 활동입니다. 조회(`ViewActivity`)는 쓰지 않고, 나머지는 바뀐 레코드를 읽은 버전 조건으로 한 트랜잭션에 씁니다.
             * @details 점수 · 진행은 서버가 처리한 일(출석 · 납품)로만 늘어난다. 같은 분개 키의 납품이 다시 오면 상태를 바꾸지 않고 지금 상태를 돌려준다.
             */
            ServiceStoreResult runActivity( ServiceCommitAttempt& connection, GuildInfo& inoutInfo, const ServiceRecord& guildRecord, GuildRole role )
            {
                using Internal                       = GuildLogicInternal;
                const GuildActivitySettings& rules   = _policy._activity;
                const uint64                 guildID = inoutInfo._guildID;
                GuildActivityState           state;
                const ServiceStoreResult     read = readActivity( connection, guildID, state );
                if ( read != ServiceStoreResult::Ok )
                    return read;

                ServiceTransaction    transaction;
                LedgerTransferRequest transfer{ _ledgerPolicy };
                LedgerTransferResult  transferResult;
                bool                  bAccountChanged = false;
                bool                  bGuildChanged   = false;
                switch ( _request._operation )
                {
                    case GuildOperation::CheckIn:
                    {
                        if ( state._account._bCheckedIn == SW_TRUE )
                            return fail( SocialResult::AlreadyCheckedIn );
                        state._account._bCheckedIn = SW_TRUE;
                        Internal::grant( rules, state, inoutInfo, _request._experiencePercent, rules._checkInExperience, rules._checkInFunds );
                        Internal::advanceQuests( rules, state, inoutInfo, _request._experiencePercent, GuildQuestMetric::CheckIn, 1 );
                        bAccountChanged = true;
                        bGuildChanged   = true;
                        break;
                    }
                    case GuildOperation::Donate:
                    {
                        const optional<LedgerAssetID> currency = LedgerAssetID::tryParse( rules._currency );
                        const bool                    bValid   = currency.has_value() && currency->isValidAmount( _request._amount ) && LedgerJournalKey::isValid( _request._journalKey );
                        if ( bValid == false )
                            return fail( SocialServiceResult::fail( OnlineError::kInvalidRequest ) );
                        transfer.addPosting( LedgerHolder::makeAccount( _request._accountID ), LedgerHolder::makeSink(), *currency, _request._amount );
                        transfer._journalKey = _request._journalKey;
                        transfer._reason     = Internal::kDonateReason;
                        transfer.setPlayerInstigator( _request._accountID, _request._now );
                        const LedgerResult staged = LedgerStore::stageTransfer( connection, transfer, transaction, transferResult );
                        if ( staged != LedgerResult::Ok )
                            return failLedger( staged );
                        if ( transferResult._bReplayed == SW_TRUE )
                            break; // 다시 온 납품이다
                        if ( _request._amount > rules._dailyDonationLimit - state._account._donated )
                            return fail( SocialResult::DailyLimit );
                        const int32 warBonus = Internal::computeBonus( rules, state, guildID, GuildEffect::WarScoreBonus );
                        state._account._donated += _request._amount;
                        state._account._contribution = Internal::addCapped( state._account._contribution, _request._amount );
                        addWarScore( state, guildID, Internal::applyBonus( _request._amount, warBonus ) );
                        Internal::grant( rules, state, inoutInfo, _request._experiencePercent, _request._amount * rules._experiencePerCurrency, _request._amount );
                        Internal::advanceQuests( rules, state, inoutInfo, _request._experiencePercent, GuildQuestMetric::Donation, _request._amount );
                        bAccountChanged = true;
                        bGuildChanged   = true;
                        break;
                    }
                    case GuildOperation::ActivateBuff:
                    {
                        const ServiceStoreResult activated = activateBuff( state, inoutInfo, role );
                        if ( activated != ServiceStoreResult::Ok )
                            return activated;
                        bGuildChanged = true;
                        break;
                    }
                    case GuildOperation::ClaimBase:
                    {
                        const ServiceStoreResult claimed = claimBase( connection, state, inoutInfo, role );
                        if ( claimed != ServiceStoreResult::Ok )
                            return claimed;
                        bGuildChanged = true;
                        break;
                    }
                    default:
                    {
                        break; // 조회
                    }
                }

                if ( bGuildChanged )
                {
                    transaction.put( GuildLogic::getActivityTable(), GuildKey{ guildID }.view(), state._guild, state._guildVersion );
                    transaction.put( GuildLogic::getGuildTable(), GuildKey{ guildID }.view(), Internal::encodeGuild( inoutInfo ), guildRecord._version );
                    if ( bAccountChanged )
                        transaction.put( GuildLogic::getAccountActivityTable(), GuildAccountKey{ _request._accountID }.view(), state._account, state._accountVersion );
                    for ( size_t index = 0; index < rules._listBase.size(); ++index )
                    {
                        if ( state._listBase[index]._bDirty == SW_TRUE )
                            transaction.put( GuildLogic::getBaseTable(), rules._listBase[index]._id, state._listBase[index]._record, state._listBase[index]._version );
                    }
                    if ( _request._operation == GuildOperation::Donate )
                    {
                        const LedgerResult committed = LedgerStore::commitTransfer( connection, transaction, transfer, transferResult );
                        if ( committed != LedgerResult::Ok )
                            return committed == LedgerResult::Conflict ? ServiceStoreResult::Conflict : ServiceStoreResult::Unavailable;
                        transferResult.appendAccountChanges( _serviceResult._listBalanceChange );
                    }
                    else
                    {
                        const ServiceStoreResult committed = connection.commit( transaction );
                        if ( committed != ServiceStoreResult::Ok )
                            return committed;
                    }
                }
                // 남의 거점은 보여 주기만 하므로 커밋한 뒤에 정리한다 — 그 길드들을 읽은 조건이 이 커밋에 붙지 않는다
                for ( GuildBaseState& base : state._listBase )
                {
                    const ServiceStoreResult settled = Internal::settleBase( connection, rules, _request._now, base );
                    if ( settled == ServiceStoreResult::Ok )
                        continue;
                    if ( bGuildChanged == false )
                        return settled;
                    break; // 이미 적용한 요청을 실패로 답하지 않는다 — 남은 거점은 저장된 그대로 보이고 다음 조회가 정리한다
                }
                _serviceResult._activity               = Internal::makeView( rules, state, inoutInfo, role, _levelCurve.computeLevel( inoutInfo._experience ) );
                _serviceResult._activity._bMayRecruit  = role >= _policy._minRecruitRole ? SW_TRUE : SW_FALSE;
                _serviceResult._activity._bMayAnnounce = role >= _policy._minAnnouncementRole ? SW_TRUE : SW_FALSE;
                return ServiceStoreResult::Ok;
            }

            /** @brief 길드 · 계정의 활동 레코드와 거점을 읽고, 지난 날짜 · 퀘스트 기간 · 만료 버프를 정리합니다. */
            ServiceStoreResult readActivity( IServiceStoreConnection& connection, uint64 guildID, GuildActivityState& outState )
            {
                const GuildActivitySettings& rules     = _policy._activity;
                const ServiceStoreResult     guildRead = GuildLogic::getActivityTable().read( connection, GuildKey{ guildID }.view(), outState._guild, &outState._guildVersion );
                const ServiceStoreResult     accountRead =
                    GuildLogic::getAccountActivityTable().read( connection, GuildAccountKey{ _request._accountID }.view(), outState._account, &outState._accountVersion );
                if ( ServiceStoreResultInfo::isReadAnswered( guildRead ) == false || ServiceStoreResultInfo::isReadAnswered( accountRead ) == false )
                    return ServiceStoreResult::Unavailable;
                const ServiceStoreResult baseRead = GuildLogicInternal::readBases( connection, rules, outState._listBase );
                if ( baseRead != ServiceStoreResult::Ok )
                    return baseRead;
                for ( GuildBaseState& base : outState._listBase ) // 규칙이 보는 것은 내 길드가 낀 거점뿐이다(단계마다 하나)
                {
                    const bool               bMine   = base._record._ownerID == guildID || base._record._attackerID == guildID;
                    const ServiceStoreResult settled = bMine ? GuildLogicInternal::settleBase( connection, rules, _request._now, base ) : ServiceStoreResult::Ok;
                    if ( settled != ServiceStoreResult::Ok )
                        return settled;
                }
                GuildAccountActivityStoreRecord& account = outState._account;
                const int64                      day     = _request._now.count() / GuildLogicInternal::kMillisecondsPerDay;
                if ( account._day != day ) // 출석과 하루 상한은 계정을 따른다 — 길드를 옮겨도 다시 받지 않는다
                {
                    account._day        = day;
                    account._donated    = 0;
                    account._bCheckedIn = SW_FALSE;
                }
                if ( account._contributionGuildID != guildID )
                {
                    account._contributionGuildID = guildID;
                    account._contribution        = 0;
                }
                const int64 period = _request._now.count() / rules._questPeriod.toMilliseconds();
                if ( outState._guild._questPeriod != period )
                {
                    outState._guild._questPeriod = period;
                    outState._guild._listQuest.clear();
                }
                VectorUtil::removeIf( outState._guild._listBuff, [this]( const GuildBuffState& buff )
                { return buff._expires <= _request._now; } );
                return ServiceStoreResult::Ok;
            }

            /** @brief 내 길드가 끼인 전쟁에 점수를 더합니다. */
            static void addWarScore( GuildActivityState& inoutState, uint64 guildID, int64 score )
            {
                for ( GuildBaseState& state : inoutState._listBase )
                {
                    GuildBaseStoreRecord& base  = state._record;
                    const bool            bMine = base._ownerID == guildID || base._attackerID == guildID;
                    if ( base._attackerID == 0 || bMine == false )
                        continue;
                    int64& side   = base._ownerID == guildID ? base._ownerScore : base._attackerScore;
                    side          = GuildLogicInternal::addCapped( side, score );
                    state._bDirty = SW_TRUE;
                }
            }

            ServiceStoreResult activateBuff( GuildActivityState& inoutState, const GuildInfo& info, GuildRole role )
            {
                const GuildActivitySettings& rules = _policy._activity;
                if ( role < rules._minBuffRole )
                    return fail( SocialResult::NotAllowed );
                const GuildBuffDef* pDef = VectorUtil::findBy<&GuildBuffDef::_id>( rules._listBuff, _request._text );
                if ( pDef == nullptr )
                    return fail( SocialServiceResult::fail( OnlineError::kNotFound ) );
                if ( _levelCurve.computeLevel( info._experience ) < pDef->_minLevel )
                    return fail( SocialResult::GuildLevelTooLow );
                vector<GuildBuffState>& listBuff = inoutState._guild._listBuff;
                if ( VectorUtil::findBy<&GuildBuffState::_id>( listBuff, pDef->_id ) != nullptr )
                    return fail( SocialResult::BuffActive );
                if ( listBuff.size() >= static_cast<size_t>( rules._maxActiveBuff ) )
                    return fail( SocialResult::BuffLimit );
                if ( inoutState._guild._funds < pDef->_cost )
                    return fail( SocialResult::NotEnoughGuildFunds );
                inoutState._guild._funds -= pDef->_cost;
                listBuff.emplace_back();
                listBuff.back()._id      = pDef->_id;
                listBuff.back()._expires = _request._now + pDef->_duration;
                return ServiceStoreResult::Ok;
            }

            /** @brief 빈 거점은 점령하고, 남의 거점은 선전포고합니다. 길드 하나는 단계마다 하나(점유 또는 도전)만 가지며, 성은 거점을 가진 길드만 노립니다. */
            ServiceStoreResult claimBase( IServiceStoreConnection& connection, GuildActivityState& inoutState, const GuildInfo& info, GuildRole role )
            {
                const GuildActivitySettings& rules = _policy._activity;
                if ( role < rules._minWarRole )
                    return fail( SocialResult::NotAllowed );
                const GuildBaseDef* pDef = VectorUtil::findBy<&GuildBaseDef::_id>( rules._listBase, _request._text );
                if ( pDef == nullptr )
                    return fail( SocialServiceResult::fail( OnlineError::kNotFound ) );
                if ( _levelCurve.computeLevel( info._experience ) < pDef->_minLevel )
                    return fail( SocialResult::GuildLevelTooLow );
                bool bHoldsNode = false;
                for ( size_t other = 0; other < inoutState._listBase.size(); ++other )
                {
                    const GuildBaseStoreRecord& base  = inoutState._listBase[other]._record;
                    const GuildBaseTier         tier  = rules._listBase[other]._tier;
                    const bool                  bMine = base._ownerID == info._guildID || base._attackerID == info._guildID;
                    if ( bMine && tier == pDef->_tier )
                        return fail( SocialResult::AlreadyHoldsBase );
                    bHoldsNode = bHoldsNode || ( tier == GuildBaseTier::Node && base._ownerID == info._guildID );
                }
                if ( pDef->_tier == GuildBaseTier::Castle && bHoldsNode == false )
                    return fail( SocialResult::NodeRequired );
                GuildBaseState&          target  = inoutState._listBase[static_cast<size_t>( pDef - rules._listBase.data() )];
                const ServiceStoreResult settled = GuildLogicInternal::settleBase( connection, rules, _request._now, target );
                if ( settled != ServiceStoreResult::Ok )
                    return settled;
                GuildBaseStoreRecord& base = target._record;
                if ( _request._now < base._protectedUntil )
                    return fail( SocialResult::BaseProtected );
                if ( base._attackerID != 0 )
                    return fail( SocialResult::WarInProgress );
                if ( inoutState._guild._funds < pDef->_cost )
                    return fail( SocialResult::NotEnoughGuildFunds );
                inoutState._guild._funds -= pDef->_cost;
                if ( base._ownerID == 0 )
                {
                    base._ownerID = info._guildID;
                }
                else
                {
                    base._attackerID = info._guildID;
                    base._warEnds    = _request._now + rules._warDuration;
                }
                target._bDirty = SW_TRUE;
                return ServiceStoreResult::Ok;
            }

            /** @brief 성공한 뒤 멤버 목록을 읽습니다. 조회이면 정보로, 변경이면 알림 대상으로 씁니다. 창고 요청(이동 · 목록 · 허용)은 멤버 정보가 바뀌지 않으므로 읽지 않습니다. */
            void collectMembers( IServiceStoreConnection& connection )
            {
                const bool bStorage     = _request._operation == GuildOperation::Deposit || _request._operation == GuildOperation::Withdraw ||
                                          _request._operation == GuildOperation::ListStorage || _request._operation == GuildOperation::GrantWithdrawal ||
                                          _request._operation == GuildOperation::RevokeWithdrawal;
                const bool bApplication = _request._operation == GuildOperation::Apply || _request._operation == GuildOperation::ListApplications ||
                                          _request._operation == GuildOperation::Reject;
                // 조회 · 출석 · 납품은 남의 화면을 바꾸라고 알릴 일이 아니다. 버프 · 거점은 알린다
                const bool bActivity = _request._operation == GuildOperation::ViewActivity || _request._operation == GuildOperation::CheckIn ||
                                       _request._operation == GuildOperation::Donate;
                const bool bSkip     = _serviceResult._guildID == 0 || _request._operation == GuildOperation::Attach || _request._operation == GuildOperation::Invite || bStorage ||
                                       bApplication || bActivity;
                if ( bSkip )
                    return;
                vector<ServiceRecord> listRecord;
                const string          prefix = GuildMemberKey::makePrefix( _serviceResult._guildID );
                if ( ServiceRecordReader::readPage( connection, GuildLogic::getMemberTable(), prefix, "", GuildLimit::kMaxMember, SortOrder::Ascending, listRecord )._result != ServiceStoreResult::Ok )
                    return; // 알림만 빠지며 클라이언트가 다시 조회한다
                for ( const ServiceRecord& record : listRecord )
                {
                    GuildMember member;
                    uint64      keyGuildID = 0;
                    const bool  bParsed    = GuildMemberKey::tryParse( record._key, keyGuildID, member._accountID ) && GuildLogicInternal::decodeMember( record, member );
                    if ( bParsed == false )
                        continue;
                    _serviceResult._listNotifyMember.push_back( member._accountID );
                    if ( _request._operation == GuildOperation::Get )
                        _serviceResult._info._listMember.push_back( member );
                }
            }

        private:
            GuildRequest             _request;
            GuildResult              _serviceResult;
            ExperienceCurve          _levelCurve;               ///< 길드 레벨 곡선의 사본이다
            GuildSettings            _policy;                   ///< 서비스 스레드에서 복사해 둔다. 저장소 스레드는 서비스를 읽지 않는다
            const ILedgerPolicy&     _ledgerPolicy;             ///< 화폐 카탈로그의 것이다. 읽기만 하므로 저장소 스레드에서 불러도 된다
            const IAccountNameIndex* _pNameIndex;               ///< 초대 대상 확인에 쓴다. 상태가 없어 저장소 스레드에서 불러도 된다
            uint8                    _bGrantRemovalPending : 1; ///< 떠나는 멤버가 받은 허용 한 쪽만 지웠다 — 요청을 처음부터 다시 돈다(`commitMemberExit`)
        };
    } // namespace

    GuildLogic::GuildLogic()
        : _completionBuffer{}
        , _notificationBuffer{}
        , _onEvent{}
        , _levelCurve{}
        , _pLedgerPolicy{ nullptr }
        , _pNameIndex{ nullptr }
        , _policy{}
        , _store{}
    {
        _levelCurve.setTable( {} ); // 테이블을 받기 전에는 모든 길드가 레벨 1 이다
    }

    void GuildLogic::initialize( ServiceStore* pStore, const GuildSettings& policy, const ILedgerPolicy& ledgerPolicy, const IAccountNameIndex* pNameIndex )
    {
        SW_ASSERT( pStore != nullptr );
        _policy        = policy;
        _pLedgerPolicy = &ledgerPolicy;
        _pNameIndex    = pNameIndex;
        _store.linkStore( pStore );
    }

    void GuildLogic::shutdown()
    {
        _store.linkStore( nullptr ); // 남은 일은 조립이 저장소 드레인으로 거둔다(예전과 같이 여기서 기다리지 않는다)
        _pLedgerPolicy = nullptr;    // 이벤트 칸은 건 쪽이 구독을 놓아 비운다
        _pNameIndex    = nullptr;
    }

    ServiceStoreResult GuildLogic::deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now )
    {
        using Internal = GuildLogicInternal;
        // 맡긴 사람이 낸 허용 부여 · 회수의 멱등 기록. 길드가 없는 계정도 지난 기록이 있으므로 길드를 읽기 전에 지운다
        const ServiceStoreResult idempotency = ServiceIdempotency::deleteAccount( connection, accountID );
        if ( idempotency != ServiceStoreResult::Ok )
            return idempotency;
        ServiceTransaction activity; // 출석 · 납품 기록
        activity.erase( GuildLogic::getAccountActivityTable(), GuildAccountKey{ accountID }.view() );
        const ServiceStoreResult activityErased = ServiceCommitRunner::commitOnce( connection, activity );
        if ( activityErased != ServiceStoreResult::Ok )
            return activityErased;
        const string prefix = GuildInviteKey::makePrefix( accountID ); // 초대와 신청 역색인이 같은 `<계정>/` 앞을 쓴다
        // 받은 초대(`<나>/<길드>`)와 그 만료 색인
        const ServiceStoreResult invites = ServiceCommitRunner::erasePrefix( connection, GuildLogic::getInviteTable(), prefix, []( const ServiceRecord& record, ServiceTransaction& inoutTransaction )
        {
            UnixMilliseconds expires;
            if ( Internal::decodeInviteExpiry( record, expires ) )
                inoutTransaction.erase( GuildLogic::getInviteExpiryTable(), ServiceTTLRule::makeTTLIndexKey( expires, record._key ) );
        } );
        if ( invites != ServiceStoreResult::Ok )
            return invites;
        // 낸 신청(역색인 `<나>/<길드>` → 신청 `<길드>/<나>`)
        const ServiceStoreResult applications =
            ServiceCommitRunner::erasePrefix( connection, GuildLogic::getAccountApplicationTable(), prefix, []( const ServiceRecord& record, ServiceTransaction& inoutTransaction )
        {
            uint64 reverseAccountID = 0;
            uint64 reverseGuildID   = 0;
            if ( GuildAccountApplicationKey::tryParse( record._key, reverseAccountID, reverseGuildID ) ) // 모양이 다른 역색인 줄에는 짝인 신청이 없다
                inoutTransaction.erase( GuildLogic::getApplicationTable(), GuildApplicationKey{ reverseGuildID, reverseAccountID }.view() );
        } );
        if ( applications != ServiceStoreResult::Ok )
            return applications;
        uint64                   guildID = 0;
        ServiceRecord            selfGuildRecord;
        const ServiceStoreResult read = connection.readRecord( GuildLogic::getAccountGuildTable(), GuildAccountKey{ accountID }.view(), selfGuildRecord );
        if ( read == ServiceStoreResult::NotFound )
            return ServiceStoreResult::Ok;
        if ( read != ServiceStoreResult::Ok )
            return read;
        if ( GuildLogic::getAccountGuildTable().decode( GuildAccountKey{ accountID }.view(), selfGuildRecord, guildID ) == false )
        {
            ServiceTransaction broken; // 지운 계정의 깨진 줄이다 — 지우기만 한다
            broken.erase( GuildLogic::getAccountGuildTable(), GuildAccountKey{ accountID }.view(), selfGuildRecord._version );
            return ServiceCommitRunner::commitOnce( connection, broken );
        }
        return GuildLogicInternal::removeMembership( connection, guildID, accountID, selfGuildRecord, now );
    }

    ServiceTTLRule GuildLogic::makeInviteTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table           = GuildLogic::getInviteTable();
        rule._ttlIndexTable   = GuildLogic::getInviteExpiryTable();
        rule._expireAfter     = expireAfter;
        rule._pfnReadTime     = &GuildLogicInternal::decodeInviteExpiry;
        rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&GuildLogicInternal::decodeInviteExpiry>();
        rule._backfillVersion = 0;
        return rule;
    }

    ServiceTTLRule GuildLogic::makeApplicationTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table           = GuildLogic::getApplicationTable();
        rule._ttlIndexTable   = GuildLogic::getApplicationExpiryTable();
        rule._expireAfter     = expireAfter;
        rule._pfnReadTime     = &GuildLogicInternal::readApplicationExpiryMs;
        rule._pfnStageErase   = &GuildLogicInternal::stageApplicationRemoval;
        rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&GuildLogicInternal::readApplicationExpiryMs>();
        rule._backfillVersion = 0;
        return rule;
    }

    bool GuildLogic::isValidName( string_view name )
    {
        const bool bSizeOk           = name.empty() == false && name.size() <= static_cast<size_t>( GuildLimit::kMaxNameSize );
        const bool bInvalidGuildName = bSizeOk == false || name.front() == ' ' || name.back() == ' ';
        if ( bInvalidGuildName )
            return false;
        size_t offset = 0;
        while ( offset < name.size() )
        {
            const uint32 codepoint = StringUtil::decodeUTF8( name, offset );
            const bool   bBad      = codepoint == CharUtil::kReplacementCodepoint || codepoint < GuildLogicInternal::kFirstPrintable ||
                                     codepoint == GuildLogicInternal::kDeleteChar;
            if ( bBad )
                return false;
        }
        return true;
    }

    void GuildLogic::submit( const GuildRequest& request, uint64 requestTag )
    {
        SW_ASSERT( _pLedgerPolicy != nullptr ); // `initialize` 앞 · `shutdown` 뒤의 요청이다
        _store.submit( [request, policy = _policy, levelCurve = _levelCurve, pLedgerPolicy = _pLedgerPolicy, pNameIndex = _pNameIndex]( IServiceStoreConnection& connection )
        {
            GuildStoreJobs runner{ request, policy, levelCurve, *pLedgerPolicy, pNameIndex };
            return runner.run( connection );
        }, [this, request, requestTag]( GuildResult& serviceResult )
        { applyServiceResult( request, requestTag, std::move( serviceResult ) ); } );
    }

    void GuildLogic::attachAccount( AccountID accountID, UnixMilliseconds now )
    {
        GuildRequest request;
        request._operation = GuildOperation::Attach;
        request._accountID = accountID;
        request._now       = now;
        submit( request, 0 );
    }

    void GuildLogic::addExperience( uint64 guildID, int64 amount, UnixMilliseconds now )
    {
        GuildRequest request;
        request._operation = GuildOperation::AddExperience;
        request._guildID   = guildID;
        request._amount    = amount;
        request._now       = now;
        submit( request, 0 );
    }

    expected<void> GuildActivitySettings::validate() const
    {
        const optional<LedgerAssetID> currency = LedgerAssetID::tryParse( _currency );
        if ( currency.has_value() == false || currency->getType() != LedgerAssetType::Currency )
            return unexpected( Error{ Error::Type::InvalidArgument, "the guild donation currency is not a currency asset id", _currency } );
        const bool bRoleInvalid = _minBuffRole >= GuildRole::Count || _minWarRole >= GuildRole::Count;
        if ( bRoleInvalid || _questPeriod.toMilliseconds() <= 0 )
            return unexpected( Error{ Error::Type::InvalidArgument, "the guild activity roles or quest period are out of range" } );
        vector<string_view> listID;
        for ( const GuildQuestDef& def : _listQuest )
        {
            listID.push_back( def._id );
        }
        for ( const GuildBuffDef& def : _listBuff )
        {
            listID.push_back( def._id );
        }
        for ( const GuildBaseDef& def : _listBase )
        {
            listID.push_back( def._id );
        }
        for ( const string_view id : listID )
        {
            if ( StringUtil::isTokenText( id, GuildLimit::kMaxIDSize, "_" ) == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "a guild activity id is empty, too long or has characters outside [a-z0-9_]", id } );
        }
        VectorUtil::sort( listID );
        if ( std::adjacent_find( listID.begin(), listID.end() ) != listID.end() )
            return unexpected( Error{ Error::Type::InvalidArgument, "the guild activity ids are not unique" } );
        return {};
    }

    expected<void> GuildLogic::setLevelTable( const vector<int64>& listLevelExperience )
    {
        int64 previous = 0;
        for ( const int64 experience : listLevelExperience )
        {
            if ( experience <= previous )
            {
                StringBuilder<constant::buffer::kMax128> detailBuilder;
                detailBuilder.appendFormat( "%# after %#", experience, previous );
                return unexpected( Error{ Error::Type::InvalidArgument, "level experience must be positive and greater than the previous level", detailBuilder.view() } );
            }
            previous = experience;
        }
        // 설정은 레벨마다의 누적 경험치이고, 곡선은 레벨 사이 차이를 든다(위에서 늘어남을 봤으니 차이는 1 이상이다).
        vector<int64> listXPToNext;
        listXPToNext.reserve( listLevelExperience.size() );
        int64 reached = 0;
        for ( const int64 experience : listLevelExperience )
        {
            listXPToNext.push_back( experience - reached );
            reached = experience;
        }
        _levelCurve.setTable( listXPToNext );
        return {};
    }

    int32 GuildLogic::computeLevel( int64 experience ) const
    {
        return _levelCurve.computeLevel( experience );
    }

    void GuildLogic::applyServiceResult( const GuildRequest& request, uint64 requestTag, GuildResult&& serviceResult )
    {
        const bool bServerOperation = request._operation == GuildOperation::Attach || request._operation == GuildOperation::AddExperience;
        const bool bSucceeded       = serviceResult._result == SocialResult::Ok;
        if ( bServerOperation == false )
        {
            GuildCompletion completion;
            completion._requestTag                        = requestTag;
            static_cast<GuildReplyContent&>( completion ) = std::move( static_cast<GuildReplyContent&>( serviceResult ) ); // 아래는 이 묶음을 읽지 않는다
            completion._info._level                       = computeLevel( completion._info._experience );
            _completionBuffer.push( std::move( completion ) );
        }
        if ( bSucceeded == false )
            return;
        if ( serviceResult._attachedID != kInvalidAccountID )
            raiseEvent( serviceResult._attachedID, serviceResult._guildID, Event::Type::MemberAttached, request._now );
        if ( serviceResult._joinedID != kInvalidAccountID )
            raiseEvent( serviceResult._joinedID, serviceResult._guildID, Event::Type::Joined, request._now );
        if ( serviceResult._leftID != kInvalidAccountID )
        {
            raiseEvent( serviceResult._leftID, serviceResult._guildID, Event::Type::Left, request._now );
            if ( serviceResult._leftID != request._accountID ) // 내보내진 사람이다. 이제 멤버 목록에 없다
                _notificationBuffer.push( SocialNotification{ SocialPresence{}, serviceResult._leftID, request._accountID, serviceResult._guildID, SocialNotificationType::GuildChanged } );
        }
        if ( serviceResult._invitedID != kInvalidAccountID )
            _notificationBuffer.push( SocialNotification{ SocialPresence{}, serviceResult._invitedID, request._accountID, serviceResult._guildID, SocialNotificationType::GuildInvited } );
        if ( request._operation == GuildOperation::Get )
            return;
        for ( const AccountID memberID : serviceResult._listNotifyMember )
        {
            if ( memberID != request._accountID )
                _notificationBuffer.push( SocialNotification{ SocialPresence{}, memberID, request._accountID, serviceResult._guildID, SocialNotificationType::GuildChanged } );
        }
    }

    void GuildLogic::raiseEvent( AccountID accountID, uint64 guildID, Event::Type type, UnixMilliseconds now )
    {
        if ( _onEvent.isBound() )
            _onEvent( Event{ accountID, guildID, now, type } );
    }

    const ServiceRecordTable<GuildStoreRecord>& GuildLogic::getGuildTable()
    {
        static const ServiceRecordTable<GuildStoreRecord> s_table{ "social_guild" };
        return s_table;
    }

    const ServiceRecordTable<GuildMemberStoreRecord>& GuildLogic::getMemberTable()
    {
        static const ServiceRecordTable<GuildMemberStoreRecord> s_table{ "social_guild_member" };
        return s_table;
    }

    const ServiceLinkTable& GuildLogic::getAccountGuildTable()
    {
        static const ServiceLinkTable s_table{ "social_account_guild" };
        return s_table;
    }

    const ServiceLinkTable& GuildLogic::getNameTable()
    {
        static const ServiceLinkTable s_table{ "social_guild_name" };
        return s_table;
    }

    const ServiceRecordTable<GuildInviteStoreRecord>& GuildLogic::getInviteTable()
    {
        static const ServiceRecordTable<GuildInviteStoreRecord> s_table{ "social_guild_invite" };
        return s_table;
    }

    const ServiceIndexTable& GuildLogic::getInviteExpiryTable()
    {
        static const ServiceIndexTable s_table{ "social_guild_invite_expiry" };
        return s_table;
    }

    const ServiceRecordTable<GuildApplicationStoreRecord>& GuildLogic::getApplicationTable()
    {
        static const ServiceRecordTable<GuildApplicationStoreRecord> s_table{ "social_guild_application" };
        return s_table;
    }

    const ServiceIndexTable& GuildLogic::getApplicationExpiryTable()
    {
        static const ServiceIndexTable s_table{ "social_guild_application_expiry" };
        return s_table;
    }

    const ServiceIndexTable& GuildLogic::getAccountApplicationTable()
    {
        static const ServiceIndexTable s_table{ "social_account_application" };
        return s_table;
    }

    const ServiceLinkTable& GuildLogic::getDepositorTable()
    {
        static const ServiceLinkTable s_table{ "social_guild_depositor" };
        return s_table;
    }

    const ServiceRecordTable<GuildGrantStoreRecord>& GuildLogic::getGrantTable()
    {
        static const ServiceRecordTable<GuildGrantStoreRecord> s_table{ "social_guild_storage_grant" };
        return s_table;
    }

    const ServiceLinkTable& GuildLogic::getSequenceTable()
    {
        static const ServiceLinkTable s_table{ "social_sequence" };
        return s_table;
    }

    const ServiceRecordTable<GuildActivityStoreRecord>& GuildLogic::getActivityTable()
    {
        static const ServiceRecordTable<GuildActivityStoreRecord> s_table{ "social_guild_activity" };
        return s_table;
    }

    const ServiceRecordTable<GuildAccountActivityStoreRecord>& GuildLogic::getAccountActivityTable()
    {
        static const ServiceRecordTable<GuildAccountActivityStoreRecord> s_table{ "social_guild_activity_account" };
        return s_table;
    }

    const ServiceRecordTable<GuildBaseStoreRecord>& GuildLogic::getBaseTable()
    {
        static const ServiceRecordTable<GuildBaseStoreRecord> s_table{ "social_guild_base" };
        return s_table;
    }
} // namespace sw
