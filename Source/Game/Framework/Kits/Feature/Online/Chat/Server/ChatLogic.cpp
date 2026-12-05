#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Server/ChatLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/Ledger.h"
#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanction.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <algorithm>
#include <limits>

namespace sw
{
    /** @brief 탈퇴 계정 귓속말 소급 정리의 진행(`chat_whisper_sweep`, 한 줄)입니다. 끝 표지가 서면 정리는 다시 훑지 않는다. */
    REFLECT()
    struct ChatWhisperSweepRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = 256 )
        string _cursor{}; ///< 다음 호출이 이어서 읽을 위치(앞 채널의 마지막 기록 키 뒤)
        PROPERTY()
        int64 _erasedTotal{ 0 };
        PROPERTY()
        bool _bDone{ false };

        ServiceRecordUnknownFields _unknownProperties{};
    };
} // namespace sw

namespace sw
{
    namespace
    {
        /** @brief 기록(`chat_history`) 키 `<채널>/<보낸 시각 16진>.<서버>.<순번>` 입니다. 키 순서가 채널 안 시각 순서다. */
        struct ChatHistoryKeyShape
        {
            static constexpr const utf8* kLayout = "%s/%t.%x.%x";
        };
        /** @brief 보낸 사람 색인(`chat_history_sender`) 키 `<보낸 사람 16진>/<보낸 시각 16진>/<기록 키>` 입니다. 탈퇴 정리가 `<보낸 사람>/` 로 열거한다. */
        struct ChatSenderKeyShape
        {
            static constexpr const utf8* kLayout = "%x/%t/%s";
        };
        using ChatHistoryKey = ServiceKey<ChatHistoryKeyShape>;
        using ChatSenderKey  = ServiceKey<ChatSenderKeyShape>;

        /** @brief 기록 키의 칸입니다(`ChatHistoryKey`). */
        struct ChatHistoryKeyParts
        {
            string_view      _channelID{};
            UnixMilliseconds _sent{};
            uint64           _serverID{ 0 };
            uint32           _sequence{ 0 };

            [[nodiscard]] bool tryParse( string_view key ) { return ChatHistoryKey::tryParse( key, _channelID, _sent, _serverID, _sequence ); }
        };

        struct ChatLogicInternal
        {
            static constexpr Duration kIndexDay = Duration::fromSeconds( constant::time::kSecondsPerDay ); ///< TTL 색인 줄 하나가 맡는 날짜 폭

            static UnixMilliseconds getDayEnd( UnixMilliseconds sent )
            {
                const int64 dayMs = kIndexDay.toMilliseconds(); // 시각 틱이 밀리초라 날짜 경계를 그 단위로 나눈다
                return UnixMilliseconds{ ( MathUtil::max<int64>( 0, sent.count() ) / dayMs + 1 ) * dayMs };
            }

            static string makeSenderIndexKey( AccountID senderID, UnixMilliseconds sent )
            {
                return ServiceTTLRule::makeTTLIndexKey( getDayEnd( sent ), ChatSenderKey::makePrefix( senderID ) );
            }

            /** @brief 보낸 사람 색인 키에서 보낸 시각을 읽습니다(TTL 쓸기 · 탈퇴 정리). */
            [[nodiscard]] static bool readSenderTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                AccountID   senderID = kInvalidAccountID;
                string_view historyKey;
                return ChatSenderKey::tryParse( record._key, senderID, outTime, historyKey );
            }

            /** @brief 채널 · 날짜의 TTL 색인 키입니다. 시각은 날짜의 끝이라 그 줄이 기간을 넘기면 그 날짜의 기록이 모두 기간을 넘겼다. */
            static string makeGroupIndexKey( string_view channelID, UnixMilliseconds sent )
            {
                return ServiceTTLRule::makeTTLIndexKey( getDayEnd( sent ), ChatHistoryKey::makePrefix( channelID ) );
            }

            /** @brief 기록 키에서 보낸 시각을 읽습니다. */
            [[nodiscard]] static bool readHistoryTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                ChatHistoryKeyParts parts;
                if ( parts.tryParse( record._key ) == false )
                    return false;
                outTime = parts._sent;
                return true;
            }

            static bool isClientJoinable( ChatChannelKind kind ) { return kind == ChatChannelKind::World || kind == ChatChannelKind::Custom; }

            static uint16 toMethod( bool bWhisper ) { return bWhisper ? ChatMethod::Whisper::kID : ChatMethod::Send::kID; }

            static constexpr const utf8* kWhisperSweepJobID          = "chat.whisper_sweep";
            static constexpr const utf8* kWhisperSweepProgressKey    = "progress";
            static constexpr int32       kWhisperSweepChannelsPerRun = 256;                                                             ///< 저장소 일 하나가 훑는 채널 상한. 남으면 다음 틱에 다시 맡겨 기록 쓰기 · 제재 읽기가 사이에 낀다
            static constexpr Duration    kWhisperSweepInterval       = Duration::fromSeconds( 10 * constant::time::kSecondsPerMinute ); ///< 저장소 문제로 멈추면 다음 회차가 잇는다

            static const ServiceRecordTable<ChatWhisperSweepRecord>& getWhisperSweepTable()
            {
                static const ServiceRecordTable<ChatWhisperSweepRecord> s_table{ "chat_whisper_sweep" };
                return s_table;
            }

            /**
             * @brief @p inoutCursor 뒤의 첫 귓속말 채널을 읽고 커서를 그 채널의 마지막 기록 키 뒤로 옮깁니다. 채널마다 기록 하나만 읽는다.
             * @details 더 없으면 @p outbEnd 가 참이다. 기록 키 모양이 아닌 줄은 @p outChannelID 를 비워 돌려주고 그 줄 뒤로만 옮긴다.
             */
            [[nodiscard]] static ServiceStoreResult readNextWhisperChannel( IServiceStoreConnection& connection, string& inoutCursor, string& outChannelID, AccountID& outLow, AccountID& outHigh,
                                                                            bool& outbEnd )
            {
                outChannelID.clear();
                vector<ServiceRecord>    listFirst;
                const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, ChatLogic::getHistoryTable(), ChatChannelID::makeWhisperPrefix(), inoutCursor, 1, SortOrder::Ascending, listFirst )._result;
                outbEnd                         = listed == ServiceStoreResult::Ok && listFirst.empty();
                if ( listed != ServiceStoreResult::Ok || outbEnd )
                    return listed;
                ChatHistoryKeyParts parts;
                if ( parts.tryParse( listFirst[0]._key ) == false || ChatChannelID::tryParseWhisper( parts._channelID, outLow, outHigh ) == false )
                {
                    inoutCursor = listFirst[0]._key;
                    return ServiceStoreResult::Ok;
                }
                outChannelID = string( parts._channelID );
                inoutCursor  = ChatHistoryKey{ parts._channelID, UnixMilliseconds{ std::numeric_limits<int64>::max() }, std::numeric_limits<uint64>::max(), std::numeric_limits<uint64>::max() }.str();
                return ServiceStoreResult::Ok;
            }

            /**
             * @brief @p accountID 가 참여자인 귓속말 채널을 모두 찾습니다. 보낸 사람 색인과 달리 받기만 한 채널과 색인보다 먼저 쓴 기록의 채널도 찾는다.
             * @details 채널 id 는 작은 계정이 앞이라 작은 계정이 @p accountID 보다 크면 더 볼 채널이 없다.
             */
            [[nodiscard]] static ServiceStoreResult findWhisperChannels( IServiceStoreConnection& connection, AccountID accountID, vector<string>& outListChannel )
            {
                string cursor;
                while ( true )
                {
                    string                   channelID;
                    AccountID                low  = kInvalidAccountID;
                    AccountID                high = kInvalidAccountID;
                    bool                     bEnd = false;
                    const ServiceStoreResult read = readNextWhisperChannel( connection, cursor, channelID, low, high, bEnd );
                    if ( read != ServiceStoreResult::Ok || bEnd )
                        return read;
                    if ( channelID.empty() )
                        continue;
                    if ( low > accountID )
                        return ServiceStoreResult::Ok;
                    if ( low == accountID || high == accountID )
                        outListChannel.push_back( std::move( channelID ) );
                }
            }

            /** @brief 귓속말 채널 하나의 기록을 상대가 보낸 것까지 지웁니다. 그 채널의 TTL 색인 줄은 대상이 비어 TTL 쓸기가 지운다. */
            [[nodiscard]] static ServiceStoreResult eraseWhisperChannel( IServiceStoreConnection& connection, string_view channelID )
            {
                return ServiceCommitRunner::erasePrefix( connection, ChatLogic::getHistoryTable(), ChatHistoryKey::makePrefix( channelID ) );
            }

            /** @brief 계정이 탈퇴를 마쳤는지 원장 묘비로 읽습니다. 한 호출 안에서 같은 계정은 @p inoutMapDeleted 로 한 번만 읽는다(채널이 작은 계정 순이다). */
            [[nodiscard]] static ServiceStoreResult readAccountDeleted( IServiceStoreConnection& connection, AccountID accountID, unordered_map<AccountID, bool>& inoutMapDeleted, bool& outbDeleted )
            {
                const auto deletedIt = inoutMapDeleted.find( accountID );
                if ( deletedIt != inoutMapDeleted.end() )
                {
                    outbDeleted = deletedIt->second;
                    return ServiceStoreResult::Ok;
                }
                const ServiceStoreResult read = Ledger::readAccountDeleted( connection, accountID, outbDeleted );
                if ( read == ServiceStoreResult::Ok )
                    inoutMapDeleted[accountID] = outbDeleted;
                return read;
            }
        };

        /** @brief 소급 정리 저장소 일이 완료로 넘기는 값입니다. */
        struct ChatWhisperSweepRun
        {
            ChatWhisperSweepReport _report{};
            ServiceStoreResult     _result{ ServiceStoreResult::Unavailable };
        };

        /** @brief 제재 상태 읽기가 완료로 넘기는 값입니다. */
        struct ChatSanctionResult
        {
            UnixMilliseconds _muteUntil{};
            uint8            _bReadOk{ SW_FALSE };
        };

        /** @brief 기록 쓰기가 완료로 넘기는 값입니다. */
        struct ChatHistoryWriteResult
        {
            int32 _rejectedCount{ 0 }; ///< 기록 레코드를 쓰지 못해 뺀 메시지 수이다
            uint8 _bCommitted{ SW_FALSE };
        };

        /** @brief 기록 읽기가 완료로 넘기는 값입니다. */
        struct ChatHistoryReadResult
        {
            vector<ChatMessage> _listMessage{};
            string              _nextCursor{};
            ChatServiceResult   _result{ ChatServiceResult::fail( OnlineError::kUnavailable ) };
        };

        /** @brief 저장소 스레드에서 도는 채팅 일입니다. 서비스 멤버를 만지지 않고 인자로 받은 값만 씁니다. */
        struct ChatStoreRun
        {
            static ChatSanctionResult readSanction( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now )
            {
                ChatSanctionResult       read;
                ServiceSanctionState     state;
                const ServiceStoreResult result = ServiceSanction::readState( connection, accountID, state );
                if ( result != ServiceStoreResult::Ok )
                    return read;
                if ( ServiceSanction::isActive( state, ServiceSanctionKind::ChatMute, now ) )
                    read._muteUntil = state._arrUntil[ServiceSanctionKind::ChatMute];
                read._bReadOk = SW_TRUE;
                return read;
            }

            /**
             * @brief 쌓인 기록과 아직 이 서버가 넣지 않은 TTL 색인 줄을 한 트랜잭션으로 씁니다. 색인 줄은 조건 없이 덮어쓴다(서버 여럿이 같은 줄을 넣어도 된다).
             * @details 기록마다 보낸 사람 색인 줄과, 묶음 안의 보낸 사람 · 날짜마다 그 TTL 색인 줄을 함께 넣는다 — 탈퇴 정리가 계정의 기록을 찾는다(쓰기 수는 `update` 가 묶음을 자를 때 잰다).
             */
            static ChatHistoryWriteResult writeHistory( IServiceStoreConnection& connection, const vector<ChatMessage>& listMessage, const vector<string>& listIndexKey )
            {
                ChatHistoryWriteResult write;
                ServiceTransaction     transaction;
                vector<string>         listSenderIndexKey;
                for ( const ChatMessage& message : listMessage )
                {
                    const ChatHistoryKey historyKey{ message._channelID, message._sent, message._serverID, message._sequence };
                    if ( transaction.tryPut( ChatLogic::getHistoryTable(), historyKey.view(), message ) == false )
                    {
                        ++write._rejectedCount; // 표가 오류 로그를 남겼다. 이 기록만 빼고 나머지는 쓴다
                        continue;
                    }
                    if ( message._senderID == kInvalidAccountID )
                        continue; // 시스템 메시지다
                    transaction.put( ChatLogic::getSenderTable(), ChatSenderKey{ message._senderID, message._sent, historyKey.view() }.view() );
                    const string senderIndexKey = ChatLogicInternal::makeSenderIndexKey( message._senderID, message._sent );
                    VectorUtil::addUnique( listSenderIndexKey, senderIndexKey );
                }
                for ( const string& senderIndexKey : listSenderIndexKey )
                {
                    transaction.put( ChatLogic::getSenderIndexTable(), senderIndexKey, ServiceRecord::kAnyVersion );
                }
                for ( const string& indexKey : listIndexKey )
                {
                    transaction.put( ChatLogic::getHistoryIndexTable(), indexKey, ServiceRecord::kAnyVersion );
                }
                const bool bCommitted = transaction.isEmpty() || ServiceCommitRunner::commitOnce( connection, transaction ) == ServiceStoreResult::Ok;
                write._bCommitted     = bCommitted ? SW_TRUE : SW_FALSE;
                return write;
            }

            /** @brief 기록을 최근 것부터 읽습니다. 커서는 앞 응답의 마지막 키이며 그보다 이전 기록부터 읽습니다. 손상된 영속 기록은 건너뛰지 않고 이 읽기를 실패로 돌려준다. */
            static ChatHistoryReadResult readHistory( IServiceStoreConnection& connection, const string& channelID, const string& cursor, int32 maxCount )
            {
                ChatHistoryReadResult read;
                vector<ServiceRecord> listRecord;
                if ( ServiceRecordReader::readPage( connection, ChatLogic::getHistoryTable(), ChatHistoryKey::makePrefix( channelID ), cursor, maxCount, SortOrder::Descending, listRecord )._result !=
                     ServiceStoreResult::Ok )
                    return read;
                for ( const ServiceRecord& record : listRecord )
                {
                    ChatMessage message;
                    if ( ChatLogic::getHistoryTable().decode( record, message ) == false )
                    {
                        read._listMessage.clear();
                        return read;
                    }
                    read._listMessage.push_back( std::move( message ) );
                }
                if ( static_cast<int32>( listRecord.size() ) == maxCount )
                    read._nextCursor = listRecord.back()._key;
                read._result = ChatResult::Ok;
                return read;
            }

            /**
             * @brief 신고한 메시지와 그 앞 기록을 읽어 신고 레코드(`ServiceReportStore`)로 남깁니다.
             * @details 기록 키는 고정 폭 16진이라 순번을 하나 올린 키가 신고한 메시지 바로 다음 키입니다. 그 키를 커서로 내림차순으로 읽으면 첫 레코드가 신고한 메시지입니다.
             *          첫 레코드가 그 메시지가 아니면 기록에 아직 없거나 지워진 것이므로 `kNotFound` 입니다. 문맥 줄은 오래된 것부터 담아 마지막 줄이 신고 대상입니다.
             */
            static ChatServiceResult writeReport( IServiceStoreConnection& connection, const ChatReportRequest& request, AccountID reporterID, uint64 uniqueID, UnixMilliseconds now,
                                                  int32 contextCount )
            {
                const ChatHistoryKey  messageKey{ request._channelID, request._sent, request._serverID, request._sequence };
                const ChatHistoryKey  cursorKey{ request._channelID, request._sent, request._serverID, static_cast<uint64>( request._sequence ) + 1 };
                vector<ServiceRecord> listRecord;
                if ( ServiceRecordReader::readPage( connection, ChatLogic::getHistoryTable(), ChatHistoryKey::makePrefix( request._channelID ), cursorKey.view(), contextCount, SortOrder::Descending,
                                                    listRecord )
                         ._result != ServiceStoreResult::Ok )
                    return ChatServiceResult::fail( OnlineError::kUnavailable );
                if ( listRecord.empty() || listRecord.front()._key != messageKey.str() )
                    return ChatServiceResult::fail( OnlineError::kNotFound );
                ServiceReport report;
                for ( auto recordIt = listRecord.rbegin(); recordIt != listRecord.rend(); ++recordIt )
                {
                    ChatMessage message;
                    if ( ChatLogic::getHistoryTable().decode( *recordIt, message ) == false )
                        return ChatServiceResult::fail( OnlineError::kUnavailable ); // 손상된 영속 기록은 건너뛰지 않고 이 신고를 실패로 돌려준다
                    ServiceReportLine& line = report._listLine.emplace_back();
                    line._senderName        = std::move( message._senderName );
                    line._text              = std::move( message._text );
                    line._senderID          = message._senderID;
                    line._sent              = message._sent;
                }
                report._targetID = report._listLine.back()._senderID;
                if ( report._targetID == reporterID )
                    return ChatServiceResult::fail( OnlineError::kInvalidRequest ); // 자기 메시지는 신고하지 않는다
                report._category   = "chat";
                report._context    = request._channelID;
                report._reason     = request._reason;
                report._reporterID = reporterID;
                report._created    = now;
                ServiceTransaction transaction;
                if ( ServiceReportStore::stageOpen( transaction, report, uniqueID ) == false )
                    return ChatServiceResult::fail( OnlineError::kInvalidRequest );
                if ( ServiceCommitRunner::commitOnce( connection, transaction ) == ServiceStoreResult::Ok )
                    return ChatResult::Ok;
                return ChatServiceResult::fail( OnlineError::kUnavailable );
            }
        };

        /** @brief 색인보다 먼저 쓴 기록의 색인 키입니다(백필). 쓰는 쪽과 같은 채널 · 날짜 줄이라 겹쳐 넣어도 한 줄이다. */
        class ChatHistoryBackfillSource final : public IServiceTTLBackfillSource
        {
        public:
            [[nodiscard]] bool makeIndexKey( IServiceStoreConnection& connection, const ServiceRecord& record, string& outIndexKey ) const override
            {
                (void)connection;
                ChatHistoryKeyParts parts;
                if ( parts.tryParse( record._key ) == false )
                    return false;
                outIndexKey = ChatLogicInternal::makeGroupIndexKey( parts._channelID, parts._sent );
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ChatLogic::ChatLogic()
        : _mapAccountToMember{}
        , _mapChannelToMember{}
        , _listHistoryQueue{}
        , _completionBuffer{}
        , _deliveryBuffer{}
        , _busTopicBuffer{}
        , _wordFilter{}
        , _spamGuard{}
        , _reportGuard{}
        , _settings{}
        , _dependencies{}
        , _presenceFinds{}
        , _serverTopic{}
        , _sequence{ 0 }
        , _reportSequence{ 0 }
        , _store{}
        , _uniqueIndexedGroupKeys{}
        , _indexedDayEnd{}
        , _whisperSweepJob{}
        , _bHistoryWriting{ SW_FALSE }
        , _bWhisperSweepDone{ SW_FALSE }
    {
    }

    ChatLogic::~ChatLogic()
    {
        shutdown();
    }

    bool ChatLogic::initialize( const ChatLogicDependencies& dependencies, const ChatLogicDesc& settings )
    {
        if ( dependencies._pStore == nullptr || dependencies._pDirectory == nullptr )
        {
            SW_LOG_ERROR_ID( "ChatLogic.ChatLogicNeedsServiceStore", "ChatLogic needs a service store and an account directory" );
            return false;
        }
        if ( settings._spam.isComplete() == false )
        {
            SW_LOG_ERROR_ID( "ChatLogic.ChatLogicNoSpamLimit", "ChatLogic needs the spam limits (_spam in the chat kit settings)" );
            return false;
        }
        const bool bReportContextOk = 0 < settings._reportContextCount && settings._reportContextCount <= ServiceReportConstant::kMaxLineCount;
        const bool bReportRateOk    = settings._reportBurst > 0 && settings._reportRefillIntervalMs > Duration::zero() && settings._sanctionCacheMs > Duration::zero();
        const bool bQueueOk         = settings._maxQueuedHistory > 0 && settings._maxPendingSendPerMember > 0 && settings._pendingSendRetryAfterMs > Duration::zero();
        if ( settings._maxChannelPerMember <= 0 || bReportContextOk == false || bReportRateOk == false || bQueueOk == false )
        {
            SW_LOG_ERROR_ID( "ChatLogic.ChatLogicNoLimits", "ChatLogic needs _maxChannelPerMember above zero (%#), _reportContextCount in 1..%# (%#), and _reportBurst (%#), _reportRefillIntervalMs (%#), _sanctionCacheMs (%#) above zero from the chat kit settings",
                             settings._maxChannelPerMember, static_cast<int32>( ServiceReportConstant::kMaxLineCount ), settings._reportContextCount, settings._reportBurst, settings._reportRefillIntervalMs.toMilliseconds(),
                             settings._sanctionCacheMs.toMilliseconds() );
            return false;
        }
        _dependencies = dependencies;
        _store.linkStore( dependencies._pStore );
        _presenceFinds.link( dependencies._pBus != nullptr ? dependencies._pPresence : nullptr ); // 버스가 없으면 다른 서버로 보낼 길이 없다
        _settings    = settings;
        _serverTopic = ChatProtocol::makeServerTopic( dependencies._serverID );
        // 정규화(건너뛸 글자)는 금칙어 거르개와 도배 방지기가 함께 쓴다 — 데이터라 없으면 서비스가 서지 않는다.
        ChatTextNormalizer normalizer;
        if ( normalizer.loadFromFile( settings._ignoredCharactersPath ) == false )
            return false;
        _spamGuard.initialize( settings._spam, normalizer );
        _reportGuard.initialize( settings._reportBurst, settings._reportRefillIntervalMs, static_cast<size_t>( settings._spam._maxTrackedAccount ) );
        // 금칙어 파일을 고른 서버가 그것을 못 읽으면 서지 않는다 - 예전에는 경고만 남기고 거르지 않은 채 열렸다(fail-open). 거르지 않으려면 옵션을 'none' 으로 밝힌다.
        if ( settings._bannedWordsPath.empty() == false && _wordFilter.loadFromFile( settings._bannedWordsPath, settings._filterMode, normalizer ) == false )
        {
            SW_LOG_ERROR_ID( "ChatLogic.ChatLogicBannedWordFile", "ChatLogic: banned word file '%#' could not be read - the chat service does not start (leave _bannedWordsFile empty to run unfiltered)", settings._bannedWordsPath.str() );
            return false;
        }
        if ( dependencies._pBus != nullptr )
        {
            _busTopicBuffer.push( ChatBusTopicChange{ _serverTopic, SW_TRUE } );                                          // 다른 서버가 보낸 귓속말을 받는다
            _busTopicBuffer.push( ChatBusTopicChange{ string( ServiceSanctionBus::kChangedTopic.getName() ), SW_TRUE } ); // GM 이 제재를 바꿨을 때 받는다. 자기 서버가 낸 것도 포함한다
            _busTopicBuffer.push( ChatBusTopicChange{ string( ChatBus::kMemberRemovalTopic.getName() ), SW_TRUE } );      // 다른 서버가 그룹 채널에서 뺀 계정을 이 서버의 멤버에서도 뺀다
        }
        if ( dependencies._pScheduler != nullptr )
        {
            // 소급 정리는 회차를 차지한 서버 하나가 돈다. 서버마다 돌리면 같은 채널을 겹쳐 훑고 진행 레코드 쓰기가 서로 Conflict 로 진다
            ScheduleDef schedule;
            schedule._jobID    = ChatLogicInternal::kWhisperSweepJobID;
            schedule._kind     = ScheduleKind::Interval;
            schedule._interval = ChatLogicInternal::kWhisperSweepInterval;
            if ( dependencies._pScheduler->registerJob( schedule, SW_DELEGATE_METHOD( ScheduledJobFunction, &ChatLogic::onWhisperSweepRun, this ) ) == false )
            {
                SW_LOG_ERROR_ID( "ChatLogic.WhisperSweepJobNotScheduled", "ChatLogic: the whisper sweep job of deleted accounts could not be scheduled" );
                return false;
            }
        }
        return true;
    }

    void ChatLogic::shutdown()
    {
        _store.flushUntilIdle();
        if ( _store.isIdle() == false )
            SW_LOG_ERROR_ID( "ChatLogic.ChatLogicShutDownStore", "ChatLogic shut down with %# store works still pending", _store.getOpenCount() );
        // 맡긴 찾기를 회수한다(기다리던 귓속말은 답 없이 버린다). 접속 상태 관리자가 이 객체보다 오래 살아도 이 객체를 부르지 않게 하려는 것이다. 저장 작업을 회수한 뒤에 한다. 그 완료가 찾기를 낼 수 있기 때문이다
        _presenceFinds.unlink();
        _mapAccountToMember.clear();
        _mapChannelToMember.clear();
        _listHistoryQueue.clear();
        _dependencies = ChatLogicDependencies{};
        _store.linkStore( nullptr );
    }

    int32 ChatLogic::getLocalMemberCount( string_view channelID ) const
    {
        const auto channelIt = _mapChannelToMember.find( string( channelID ) );
        return channelIt != _mapChannelToMember.end() ? static_cast<int32>( channelIt->second.size() ) : 0;
    }

    ChatLogic::Member* ChatLogic::ensureMember( AccountID accountID, UnixMilliseconds now )
    {
        const auto memberIt = _mapAccountToMember.find( accountID );
        if ( memberIt != _mapAccountToMember.end() )
            return &memberIt->second;
        AccountIdentity identity;
        if ( _dependencies._pDirectory == nullptr || _dependencies._pDirectory->findIdentity( accountID, identity ) == false )
            return nullptr; // 이 서버에 접속하지 않은 계정이다. 호스트가 인증했다면 생기지 않는다
        Member& member      = _mapAccountToMember[accountID];
        member._displayName = identity._displayName;
        startSanctionRead( accountID, member, now );
        return &member;
    }

    bool ChatLogic::isSanctionFresh( const Member& member, UnixMilliseconds now ) const
    {
        return member._sanctionRead.has_value() && now - *member._sanctionRead < _settings._sanctionCacheMs;
    }

    void ChatLogic::startSanctionRead( AccountID accountID, Member& member, UnixMilliseconds now )
    {
        if ( member._bSanctionReading == SW_TRUE )
            return;
        member._bSanctionReading = SW_TRUE;
        _store.submit( [accountID, now]( IServiceStoreConnection& connection )
        { return ChatStoreRun::readSanction( connection, accountID, now ); },
                       [this, accountID, now]( const ChatSanctionResult& read )
        { applySanction( accountID, read._muteUntil, read._bReadOk == SW_TRUE, now ); } );
    }

    void ChatLogic::applySanction( AccountID accountID, UnixMilliseconds muteUntil, bool bReadOk, UnixMilliseconds now )
    {
        const auto memberIt = _mapAccountToMember.find( accountID );
        if ( memberIt == _mapAccountToMember.end() )
            return; // 그사이 떠났다
        Member& member           = memberIt->second;
        member._bSanctionReading = SW_FALSE;
        if ( member._bSanctionChanged == SW_TRUE )
        {
            member._bSanctionChanged = SW_FALSE;
            startSanctionRead( accountID, member, now ); // 기다리던 말은 새 값을 읽은 뒤에 처리한다
            return;
        }
        if ( bReadOk )
        {
            member._muteUntil    = muteUntil;
            member._sanctionRead = now;
        }
        vector<PendingSend> listPending;
        listPending.swap( member._listPendingSend );
        for ( const PendingSend& send : listPending )
        {
            if ( member._sanctionRead.has_value() == false )
            {
                completeSimple( ChatLogicInternal::toMethod( send._recipientID != kInvalidAccountID ), send._requestTag, ChatServiceResult::fail( OnlineError::kUnavailable ) );
                continue;
            }
            processSend( accountID, member, send );
        }
    }

    void ChatLogic::refreshSanction( AccountID accountID )
    {
        const auto memberIt = _mapAccountToMember.find( accountID );
        if ( memberIt == _mapAccountToMember.end() )
            return;
        memberIt->second._sanctionRead.reset();
        memberIt->second._bSanctionChanged = memberIt->second._bSanctionReading;
    }

    void ChatLogic::completeSimple( uint16 method, uint64 requestTag, ChatServiceResult result, Duration retryAfter )
    {
        ChatCompletion completion;
        completion._method     = method;
        completion._requestTag = requestTag;
        completion._result     = result;
        completion._retryAfter = retryAfter;
        _completionBuffer.push( std::move( completion ) );
    }

    void ChatLogic::completeMessage( uint16 method, uint64 requestTag, ChatMessage&& message )
    {
        ChatCompletion completion;
        completion._method     = method;
        completion._requestTag = requestTag;
        completion._message    = std::move( message );
        _completionBuffer.push( std::move( completion ) );
    }

    void ChatLogic::addLocalMember( AccountID accountID, Member& member, const string& channelID )
    {
        member._listChannel.push_back( channelID );
        vector<AccountID>& listMember = _mapChannelToMember[channelID];
        listMember.push_back( accountID );
        if ( listMember.size() == 1 && _dependencies._pBus != nullptr )
            _busTopicBuffer.push( ChatBusTopicChange{ ChatProtocol::makeChannelTopic( channelID ), SW_TRUE } );
    }

    void ChatLogic::removeLocalMember( AccountID accountID, Member& member, const string& channelID )
    {
        VectorUtil::removeValue( member._listChannel, channelID );
        const auto channelIt = _mapChannelToMember.find( channelID );
        if ( channelIt == _mapChannelToMember.end() )
            return;
        vector<AccountID>& listMember = channelIt->second;
        VectorUtil::removeValue( listMember, accountID );
        if ( listMember.empty() == false )
            return;
        _mapChannelToMember.erase( channelIt );
        if ( _dependencies._pBus != nullptr )
            _busTopicBuffer.push( ChatBusTopicChange{ ChatProtocol::makeChannelTopic( channelID ), SW_FALSE } );
    }

    ChatServiceResult ChatLogic::addMember( AccountID accountID, string_view channelID, UnixMilliseconds now )
    {
        ChatChannelKind kind = ChatChannelKind::World;
        if ( ChatChannelID::tryParse( channelID, kind ) == false || kind == ChatChannelKind::Whisper )
            return ChatServiceResult::fail( OnlineError::kInvalidRequest );
        Member* pMember = ensureMember( accountID, now );
        if ( pMember == nullptr )
            return ChatResult::TargetOffline;
        const string id( channelID );
        if ( VectorUtil::contains( pMember->_listChannel, id ) )
            return ChatResult::Ok;
        if ( static_cast<int32>( pMember->_listChannel.size() ) >= _settings._maxChannelPerMember )
            return ChatResult::TooManyChannels;
        addLocalMember( accountID, *pMember, id );
        return ChatResult::Ok;
    }

    void ChatLogic::removeMember( AccountID accountID, string_view channelID )
    {
        const auto memberIt = _mapAccountToMember.find( accountID );
        if ( memberIt != _mapAccountToMember.end() )
            removeLocalMember( accountID, memberIt->second, string( channelID ) );
    }

    void ChatLogic::removeGroupMember( AccountID accountID, string_view channelID )
    {
        removeMember( accountID, channelID );
        if ( _dependencies._pBus == nullptr )
            return;
        ChatMemberRemoval removal;
        removal._channelID = string( channelID );
        removal._accountID = accountID;
        (void)ChatBus::kMemberRemovalTopic.publish( *_dependencies._pBus, removal ); // 실패는 발행이 로그에 남겼다 — 그 서버의 멤버는 계정이 떠날 때 빠진다
    }

    void ChatLogic::removeAccount( AccountID accountID )
    {
        const auto memberIt = _mapAccountToMember.find( accountID );
        if ( memberIt == _mapAccountToMember.end() )
            return;
        const vector<string> listChannel = memberIt->second._listChannel;
        for ( const string& channelID : listChannel )
        {
            removeLocalMember( accountID, memberIt->second, channelID );
        }
        for ( const PendingSend& send : memberIt->second._listPendingSend )
        {
            completeSimple( ChatLogicInternal::toMethod( send._recipientID != kInvalidAccountID ), send._requestTag, ChatServiceResult::fail( OnlineError::kUnavailable ) );
        }
        _mapAccountToMember.erase( memberIt );
        _spamGuard.remove( accountID );
    }

    void ChatLogic::joinChannel( AccountID accountID, string_view channelID, UnixMilliseconds now, uint64 requestTag )
    {
        ChatChannelKind kind = ChatChannelKind::World;
        if ( ChatChannelID::tryParse( channelID, kind ) == false )
        {
            completeSimple( ChatMethod::Join::kID, requestTag, ChatServiceResult::fail( OnlineError::kInvalidRequest ) );
            return;
        }
        if ( ChatLogicInternal::isClientJoinable( kind ) == false )
        {
            completeSimple( ChatMethod::Join::kID, requestTag, ChatResult::NotJoinable );
            return;
        }
        completeSimple( ChatMethod::Join::kID, requestTag, addMember( accountID, channelID, now ) );
    }

    void ChatLogic::leaveChannel( AccountID accountID, string_view channelID, uint64 requestTag )
    {
        ChatChannelKind kind = ChatChannelKind::World;
        if ( ChatChannelID::tryParse( channelID, kind ) == false || ChatLogicInternal::isClientJoinable( kind ) == false )
        {
            completeSimple( ChatMethod::Leave::kID, requestTag, ChatResult::NotJoinable );
            return;
        }
        removeMember( accountID, channelID );
        completeSimple( ChatMethod::Leave::kID, requestTag, ChatResult::Ok );
    }

    void ChatLogic::sendMessage( AccountID accountID, string_view channelID, string_view text, UnixMilliseconds now, uint64 requestTag )
    {
        submitSend( accountID, PendingSend{ string( channelID ), string( text ), requestTag, now, kInvalidAccountID } );
    }

    void ChatLogic::sendWhisper( AccountID accountID, AccountID recipientID, string_view text, UnixMilliseconds now, uint64 requestTag )
    {
        if ( recipientID == kInvalidAccountID || recipientID == accountID )
        {
            completeSimple( ChatMethod::Whisper::kID, requestTag, ChatServiceResult::fail( OnlineError::kInvalidRequest ) );
            return;
        }
        submitSend( accountID, PendingSend{ ChatChannelID::makeWhisper( accountID, recipientID ), string( text ), requestTag, now, recipientID } );
    }

    void ChatLogic::submitSend( AccountID accountID, PendingSend&& send )
    {
        const uint16 method  = ChatLogicInternal::toMethod( send._recipientID != kInvalidAccountID );
        Member*      pMember = ensureMember( accountID, send._now );
        if ( pMember == nullptr )
        {
            completeSimple( method, send._requestTag, ChatResult::NotMember );
            return;
        }
        if ( pMember->_sanctionRead.has_value() == false )
        {
            if ( static_cast<int32>( pMember->_listPendingSend.size() ) >= _settings._maxPendingSendPerMember )
            {
                completeSimple( method, send._requestTag, ChatResult::RateLimited, _settings._pendingSendRetryAfterMs );
                return;
            }
            const UnixMilliseconds now = send._now;
            pMember->_listPendingSend.push_back( std::move( send ) );
            startSanctionRead( accountID, *pMember, now );
            return;
        }
        if ( isSanctionFresh( *pMember, send._now ) == false )
            startSanctionRead( accountID, *pMember, send._now ); // 캐시된 이전 값으로 지금 처리하고, 뒤에서 새로 읽는다
        processSend( accountID, *pMember, send );
    }

    ChatServiceResult ChatLogic::prepareText( AccountID accountID, Member& member, string_view text, UnixMilliseconds now, string& outText, Duration& outRetryAfter )
    {
        outRetryAfter = Duration::zero();
        if ( text.empty() || text.size() > static_cast<size_t>( ChatLimit::kMaxTextSize ) )
            return ChatServiceResult::fail( OnlineError::kInvalidRequest );
        if ( member._muteUntil.count() != 0 && now < member._muteUntil )
        {
            outRetryAfter = member._muteUntil - now;
            return ChatResult::Muted;
        }
        const ChatSpamResult spam = _spamGuard.check( accountID, text, now, outRetryAfter );
        if ( spam == ChatSpamResult::RateLimited )
            return ChatResult::RateLimited;
        if ( spam == ChatSpamResult::Repeated )
            return ChatResult::Repeated;
        switch ( _wordFilter.apply( text, outText ) )
        {
            case ChatFilterResult::Rejected:
                return ChatResult::Rejected;
            case ChatFilterResult::InvalidText:
                return ChatServiceResult::fail( OnlineError::kInvalidRequest );
            default:
                return ChatResult::Ok;
        }
    }

    void ChatLogic::processSend( AccountID accountID, Member& member, const PendingSend& send )
    {
        const bool      bWhisper = send._recipientID != kInvalidAccountID;
        const uint16    method   = ChatLogicInternal::toMethod( bWhisper );
        ChatChannelKind kind     = ChatChannelKind::Whisper;
        if ( bWhisper == false )
        {
            const bool bMember = VectorUtil::contains( member._listChannel, send._channelID );
            if ( ChatChannelID::tryParse( send._channelID, kind ) == false || bMember == false )
            {
                completeSimple( method, send._requestTag, ChatResult::NotMember );
                return;
            }
        }
        string                  filtered;
        Duration                retryAfter;
        const ChatServiceResult prepared = prepareText( accountID, member, send._text, send._now, filtered, retryAfter );
        if ( prepared != ChatResult::Ok )
        {
            completeSimple( method, send._requestTag, prepared, retryAfter );
            return;
        }

        ChatMessage message;
        message._channelID   = send._channelID;
        message._kind        = kind;
        message._senderID    = accountID;
        message._senderName  = member._displayName;
        message._recipientID = send._recipientID;
        message._text        = std::move( filtered );
        message._sent        = send._now;
        message._serverID    = _dependencies._serverID;
        message._sequence    = ++_sequence;

        if ( bWhisper == false )
        {
            deliverToChannel( message ); // 보낸 사람도 알림으로 받는다. 되울림과는 별개이며 다른 창이 같은 채널을 보고 있을 수 있기 때문이다
            publishMessage( ChatBus::kChannelTopic, message._channelID, message );
            queueHistory( message );
            completeMessage( method, send._requestTag, std::move( message ) );
            return;
        }
        if ( _dependencies._pDirectory->isAccountOnline( send._recipientID ) )
        {
            deliverWhisperLocally( message );
            queueHistory( message );
            completeMessage( method, send._requestTag, std::move( message ) );
            return;
        }
        // 다른 서버에 있으면 접속 상태로 서버를 찾는다. 답은 항상 나중에 온다(접속 상태 · 버스가 없으면 맡지 않는다)
        const uint64 requestTag = send._requestTag;
        const bool   bFinding   = _presenceFinds.findByAccount( send._recipientID, accountID, [this, message = std::move( message ), requestTag]( const AccountPresenceResult& result ) mutable
            { handleWhisperPresenceResult( result, std::move( message ), requestTag ); } );
        if ( bFinding == false )
            completeSimple( method, requestTag, ChatResult::TargetOffline );
    }

    void ChatLogic::handleWhisperPresenceResult( const AccountPresenceResult& result, ChatMessage&& message, uint64 requestTag )
    {
        if ( result.isOnline() == false || result._serverID == _dependencies._serverID )
        {
            completeSimple( ChatMethod::Whisper::kID, requestTag, ChatResult::TargetOffline ); // 이 서버였다면 그사이 떠난 것이다
            return;
        }
        publishMessage( ChatBus::kServerTopic, ServiceKeyUtil::makeHex64( result._serverID ), message );
        queueHistory( message );
        completeMessage( ChatMethod::Whisper::kID, requestTag, std::move( message ) ); // 받는 서버가 차단으로 버려도 보낸 사람에게는 보낸 것으로 보인다
    }

    void ChatLogic::publishMessage( const ServerBusTopicFamily<ChatMessage>& family, string_view suffix, const ChatMessage& message ) const
    {
        if ( _dependencies._pBus == nullptr )
            return;
        (void)family.publish( *_dependencies._pBus, suffix, message ); // 실패는 발행이 오류 로그로 남겼다. 기록 레코드가 원본이다
    }

    void ChatLogic::deliverToChannel( const ChatMessage& message )
    {
        const auto channelIt = _mapChannelToMember.find( message._channelID );
        if ( channelIt == _mapChannelToMember.end() )
            return;
        for ( const AccountID recipientID : channelIt->second )
        {
            if ( recipientID != message._senderID && isLiveDeliveryAllowed( recipientID, message._senderID ) == false )
                continue; // 막은 사람의 채널 말은 받는 쪽에게 보이지 않는다
            _deliveryBuffer.push( ChatDelivery{ message, recipientID } );
        }
    }

    void ChatLogic::deliverWhisperLocally( const ChatMessage& message )
    {
        if ( isLiveDeliveryAllowed( message._recipientID, message._senderID ) == false )
            return;
        _deliveryBuffer.push( ChatDelivery{ message, message._recipientID } );
    }

    bool ChatLogic::isLiveDeliveryAllowed( AccountID recipientID, AccountID senderID ) const
    {
        // 받는 사람의 관계를 아직 읽지 않았으면(Unknown) 실시간으로 보내지 않는다. 막은 사람의 말이 로그인 직후에 새지 않게 하고, 글은 기록에 남아 관계를 읽은 뒤 기록 읽기로 본다.
        return _dependencies._pBlockList == nullptr || _dependencies._pBlockList->queryBlock( recipientID, senderID ) == AccountBlockState::NotBlocked;
    }

    void ChatLogic::handleBusMessage( const ServerBusMessage& busMessage )
    {
        if ( ServiceSanctionBus::kChangedTopic.matches( busMessage ) )
        {
            ServiceSanctionChanged changed;
            if ( ServiceSanctionBus::kChangedTopic.read( busMessage, changed ) == ServerBusReadResult::Read )
                refreshSanction( changed._accountID ); // 못 읽으면 묵힘 시한 안에 다시 읽는다
            return;
        }
        if ( ChatBus::kMemberRemovalTopic.matches( busMessage ) )
        {
            ChatMemberRemoval removal;
            if ( ChatBus::kMemberRemovalTopic.read( busMessage, removal ) == ServerBusReadResult::Read )
                removeMember( removal._accountID, removal._channelID ); // 자기 서버가 낸 것도 받는다 — 이미 뺐으면 아무것도 하지 않는다
            return;
        }
        ChatMessage               message;
        const bool                bChannelTopic = ChatBus::kChannelTopic.matches( busMessage );
        const ServerBusReadResult result        = bChannelTopic ? ChatBus::kChannelTopic.read( busMessage, message ) : ChatBus::kServerTopic.read( busMessage, message );
        if ( result != ServerBusReadResult::Read || message._serverID == _dependencies._serverID )
            return;
        if ( message._kind == ChatChannelKind::Whisper )
        {
            const bool bDeliverWhisper = busMessage.getTopic() == _serverTopic && _dependencies._pDirectory != nullptr && _dependencies._pDirectory->isAccountOnline( message._recipientID );
            if ( bDeliverWhisper )
                deliverWhisperLocally( message );
            return;
        }
        if ( busMessage.getTopic() == ChatProtocol::makeChannelTopic( message._channelID ) )
            deliverToChannel( message );
    }

    void ChatLogic::queueHistory( const ChatMessage& message )
    {
        if ( static_cast<int32>( _listHistoryQueue.size() ) >= _settings._maxQueuedHistory )
        {
            SW_LOG_WARNING_ID( "ChatLogic.ChatLogicChatHistoryQueue", "ChatLogic: chat history queue is full (%#) - dropping the oldest record", _listHistoryQueue.size() );
            _listHistoryQueue.pop_front();
        }
        _listHistoryQueue.push_back( message );
    }

    void ChatLogic::update( UnixMilliseconds now )
    {
        if ( _store.hasStore() && _whisperSweepJob.tryStart( now ) )
            startWhisperSweep();
        const bool bNothingToFlush = _store.hasStore() == false || _bHistoryWriting == SW_TRUE || _listHistoryQueue.empty();
        if ( bNothingToFlush )
            return;
        const UnixMilliseconds dayEnd = ChatLogicInternal::getDayEnd( now );
        if ( dayEnd != _indexedDayEnd )
        {
            _uniqueIndexedGroupKeys.clear(); // 지난 날짜의 줄은 이미 넣었다. 늦게 온 지난 날짜 기록은 줄을 다시 넣어도 된다(덮어쓴다)
            _indexedDayEnd = dayEnd;
        }
        // 기록 하나는 쓰기 둘(기록 · 보낸 사람 색인), 이 서버가 아직 넣지 않은 채널 · 날짜는 색인 줄 하나, 묶음 안의 보낸 사람 · 날짜마다 그 TTL 색인 줄 하나가 더 든다.
        // 합이 트랜잭션 상한을 넘지 않게 자른다.
        vector<string> listIndexKey;
        vector<string> listSenderIndexKey;
        size_t         takeCount = 0;
        while ( takeCount < _listHistoryQueue.size() && takeCount < static_cast<size_t>( _settings._historyFlushMax ) )
        {
            const ChatMessage& message    = _listHistoryQueue[takeCount];
            const string       indexKey   = ChatLogicInternal::makeGroupIndexKey( message._channelID, message._sent );
            const bool         bNewGroup  = _uniqueIndexedGroupKeys.count( indexKey ) == 0 && VectorUtil::contains( listIndexKey, indexKey ) == false;
            const string       senderKey  = message._senderID == kInvalidAccountID ? string() : ChatLogicInternal::makeSenderIndexKey( message._senderID, message._sent );
            const bool         bNewSender = senderKey.empty() == false && VectorUtil::contains( listSenderIndexKey, senderKey ) == false;
            const size_t       writeCount = ( takeCount + 1 ) * 2 + listIndexKey.size() + listSenderIndexKey.size() + ( bNewGroup ? 1 : 0 ) + ( bNewSender ? 1 : 0 );
            if ( writeCount > static_cast<size_t>( ServiceTransaction::kMaxWriteCount ) )
                break;
            if ( bNewGroup )
                listIndexKey.push_back( indexKey );
            if ( bNewSender )
                listSenderIndexKey.push_back( senderKey );
            ++takeCount;
        }
        vector<ChatMessage> listMessage;
        listMessage.reserve( takeCount );
        for ( size_t index = 0; index < takeCount; ++index )
        {
            listMessage.push_back( std::move( _listHistoryQueue.front() ) );
            _listHistoryQueue.pop_front();
        }
        _bHistoryWriting         = SW_TRUE;
        const int32 messageCount = static_cast<int32>( listMessage.size() );
        _store.submit( [listMessage = std::move( listMessage ), listIndexKey]( IServiceStoreConnection& connection )
        { return ChatStoreRun::writeHistory( connection, listMessage, listIndexKey ); },
                       [this, messageCount, listIndexKey]( const ChatHistoryWriteResult& write, ServiceStoreCompletion completion )
        { applyHistoryWrite( write._bCommitted == SW_TRUE, messageCount - write._rejectedCount, write._rejectedCount, listIndexKey, completion ); } );
    }

    ServiceTTLRule ChatLogic::makeTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table           = ChatLogic::getHistoryTable();
        rule._ttlIndexTable   = ChatLogic::getHistoryIndexTable();
        rule._expireAfter     = expireAfter;
        rule._pfnReadTime     = &ChatLogicInternal::readHistoryTimeMs;
        rule._pBackfillSource = make_shared<ChatHistoryBackfillSource>();
        rule._backfillVersion = 0;
        return rule;
    }

    ServiceTTLRule ChatLogic::makeSenderTTLRule( Duration expireAfter )
    {
        // 백필은 없다 — 색인보다 먼저 쓴 기록은 보낸 사람 줄이 없고, 기록 TTL(같은 기간)이 지운다
        ServiceTTLRule rule;
        rule._table         = ChatLogic::getSenderTable();
        rule._ttlIndexTable = ChatLogic::getSenderIndexTable();
        rule._expireAfter   = expireAfter;
        rule._pfnReadTime   = &ChatLogicInternal::readSenderTimeMs;
        return rule;
    }

    ServiceStoreResult ChatLogic::deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now )
    {
        (void)now;
        using Internal         = ChatLogicInternal;
        const string    prefix = ChatSenderKey::makePrefix( accountID );
        constexpr int32 kPage  = 20; ///< 줄 하나에 지우기 셋(색인 · 기록 · TTL 색인 줄)까지라 트랜잭션 상한 안이다
        static_assert( kPage * 3 <= ServiceTransaction::kMaxWriteCount, "a page of sender rows must fit one transaction" );
        while ( true )
        {
            vector<ServiceRecord>    listSender;
            const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, ChatLogic::getSenderTable(), prefix, "", kPage, SortOrder::Ascending, listSender )._result;
            if ( listed != ServiceStoreResult::Ok )
                return listed;
            if ( listSender.empty() )
                break;
            ServiceTransaction transaction;
            vector<string>     listSenderIndexKey; // 같은 날짜의 줄이 쪽 안에 여럿이어도 TTL 색인 줄은 한 번만 지운다(같은 키를 두 번 쓰는 트랜잭션은 거절된다)
            for ( const ServiceRecord& record : listSender )
            {
                transaction.erase( ChatLogic::getSenderTable(), record._key, record._version );
                AccountID        senderID = kInvalidAccountID;
                UnixMilliseconds sent{};
                string_view      historyKey;
                if ( ChatSenderKey::tryParse( record._key, senderID, sent, historyKey ) == false || historyKey.empty() )
                    continue; // 깨진 색인 줄이다. 지우기만 한다
                transaction.erase( ChatLogic::getHistoryTable(), historyKey );
                const string senderIndexKey = Internal::makeSenderIndexKey( accountID, sent );
                if ( VectorUtil::contains( listSenderIndexKey, senderIndexKey ) == false )
                {
                    transaction.erase( ChatLogic::getSenderIndexTable(), senderIndexKey );
                    listSenderIndexKey.push_back( senderIndexKey );
                }
            }
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
            if ( committed != ServiceStoreResult::Ok )
                return committed;
        }
        vector<string>           listWhisperChannel;
        const ServiceStoreResult found = Internal::findWhisperChannels( connection, accountID, listWhisperChannel );
        if ( found != ServiceStoreResult::Ok )
            return found;
        for ( const string& channelID : listWhisperChannel )
        {
            const ServiceStoreResult erased = Internal::eraseWhisperChannel( connection, channelID );
            if ( erased != ServiceStoreResult::Ok )
                return erased;
        }
        return ServiceStoreResult::Ok;
    }

    ServiceStoreResult ChatLogic::sweepDeletedAccountWhisperChannels( IServiceStoreConnection& connection, int32 maxChannelCount, ChatWhisperSweepReport& outReport )
    {
        using Internal = ChatLogicInternal;
        outReport      = ChatWhisperSweepReport{};
        ChatWhisperSweepRecord   progress;
        uint64                   progressVersion = ServiceRecord::kAbsentVersion;
        const ServiceStoreResult read            = Internal::getWhisperSweepTable().read( connection, Internal::kWhisperSweepProgressKey, progress, &progressVersion );
        if ( read != ServiceStoreResult::Ok && read != ServiceStoreResult::NotFound && read != ServiceStoreResult::Corrupt )
            return read;
        if ( read != ServiceStoreResult::Ok )
            progress = ChatWhisperSweepRecord{}; // 깨진 진행(표가 오류 로그를 남겼다)은 처음부터 다시 훑는다. 지운 채널은 다시 봐도 비어 있다
        outReport._erasedTotal = progress._erasedTotal;
        if ( progress._bDone )
        {
            outReport._bDone = SW_TRUE;
            return ServiceStoreResult::Ok;
        }
        // 지울 근거는 채널 id 의 참여자 칸과 원장 묘비 둘뿐이다. 묘비가 없는 계정(유예 중인 탈퇴 예약 포함)의 채널은 남긴다
        unordered_map<AccountID, bool> mapDeleted;
        for ( int32 visitedCount = 0; visitedCount < maxChannelCount; ++visitedCount )
        {
            string                   channelID;
            AccountID                low    = kInvalidAccountID;
            AccountID                high   = kInvalidAccountID;
            bool                     bEnd   = false;
            const ServiceStoreResult listed = Internal::readNextWhisperChannel( connection, progress._cursor, channelID, low, high, bEnd );
            if ( listed != ServiceStoreResult::Ok )
                return listed;
            if ( bEnd )
            {
                progress._bDone = true;
                break;
            }
            if ( channelID.empty() )
                continue;
            bool               bLowDeleted  = false;
            bool               bHighDeleted = false;
            ServiceStoreResult deletedRead  = Internal::readAccountDeleted( connection, low, mapDeleted, bLowDeleted );
            if ( deletedRead == ServiceStoreResult::Ok && bLowDeleted == false )
                deletedRead = Internal::readAccountDeleted( connection, high, mapDeleted, bHighDeleted );
            if ( deletedRead != ServiceStoreResult::Ok )
                return deletedRead;
            if ( bLowDeleted == false && bHighDeleted == false )
                continue;
            const ServiceStoreResult erased = Internal::eraseWhisperChannel( connection, channelID );
            if ( erased != ServiceStoreResult::Ok )
                return erased;
            ++outReport._erasedCount;
        }
        progress._erasedTotal += outReport._erasedCount;
        ServiceTransaction transaction;
        transaction.put( Internal::getWhisperSweepTable(), Internal::kWhisperSweepProgressKey, progress, progressVersion );
        const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
        if ( committed != ServiceStoreResult::Ok )
            return committed;
        outReport._erasedTotal = progress._erasedTotal;
        outReport._bDone       = progress._bDone ? SW_TRUE : SW_FALSE;
        outReport._bFinished   = outReport._bDone;
        return ServiceStoreResult::Ok;
    }

    void ChatLogic::onWhisperSweepRun( const ScheduledRun& run )
    {
        if ( _bWhisperSweepDone == SW_TRUE )
        {
            _dependencies._pScheduler->completeRun( run, true );
            return;
        }
        _whisperSweepJob.holdRun( run );
    }

    void ChatLogic::startWhisperSweep()
    {
        _store.submit( []( IServiceStoreConnection& connection )
        {
            ChatWhisperSweepRun run;
            run._result = ChatLogic::sweepDeletedAccountWhisperChannels( connection, ChatLogicInternal::kWhisperSweepChannelsPerRun, run._report );
            return run;
        }, [this]( const ChatWhisperSweepRun& run, ServiceStoreCompletion completion )
        { applyWhisperSweep( run._result, run._report, completion ); } );
    }

    void ChatLogic::applyWhisperSweep( ServiceStoreResult result, const ChatWhisperSweepReport& report, ServiceStoreCompletion completion )
    {
        _whisperSweepJob.finish();
        if ( report._bFinished == SW_TRUE )
            SW_LOG_INFO_ID( "ChatLogic.WhisperSweepFinished", "ChatLogic: the whisper history of deleted accounts was erased (%# channels)", report._erasedTotal );
        if ( result == ServiceStoreResult::Ok && report._bDone == SW_FALSE )
        {
            _whisperSweepJob.request(); // 상한까지 훑었다. 같은 회차를 들고 다음 틱에 잇는다
            return;
        }
        if ( report._bDone == SW_TRUE )
            _bWhisperSweepDone = SW_TRUE;
        if ( result != ServiceStoreResult::Ok && completion.isCancelled() == false ) // 종료 때문에 취소된 일은 경고하지 않는다
            SW_LOG_WARNING_ID( "ChatLogic.WhisperSweepStopped", "ChatLogic: the whisper sweep of deleted accounts stopped (store result %#) - the next scheduled run continues", static_cast<int32>( result ) );
        ScheduledRun run;
        if ( _whisperSweepJob.takeHeldRun( run ) && _dependencies._pScheduler != nullptr )
            _dependencies._pScheduler->completeRun( run, result == ServiceStoreResult::Ok );
    }

    void ChatLogic::applyHistoryWrite( bool bCommitted, int32 messageCount, int32 rejectedCount, const vector<string>& listIndexKey, ServiceStoreCompletion completion )
    {
        _bHistoryWriting = SW_FALSE;
        if ( bCommitted )
        {
            // 커밋한 줄만 넣었다고 적는다 - 실패한 쓰기의 줄을 적으면 같은 날짜의 다음 기록이 색인 없이 남는다
            for ( const string& indexKey : listIndexKey )
            {
                _uniqueIndexedGroupKeys.insert( indexKey );
            }
        }
        if ( bCommitted == false && completion.isCancelled() == false ) // 종료 때문에 취소된 쓰기는 경고하지 않는다(기록은 어느 쪽이든 버려진다)
            SW_LOG_WARNING_ID( "ChatLogic.ChatLogicChatHistoryRecords", "ChatLogic: %# chat history records were not stored (store unavailable) - they are dropped", messageCount );
        if ( rejectedCount > 0 )
            SW_LOG_ERROR_ID( "ChatLogic.ChatLogicChatHistoryRecords2", "ChatLogic: %# chat history records could not be written - they are dropped", rejectedCount );
    }

    bool ChatLogic::isWhisperParticipant( AccountID accountID, string_view channelID ) const
    {
        AccountID low  = kInvalidAccountID;
        AccountID high = kInvalidAccountID;
        return ChatChannelID::tryParseWhisper( channelID, low, high ) && ( low == accountID || high == accountID );
    }

    void ChatLogic::readHistory( AccountID accountID, string_view channelID, string_view cursor, int32 maxCount, uint64 requestTag )
    {
        ChatChannelKind kind                   = ChatChannelKind::World;
        const bool      bInvalidHistoryRequest = ChatChannelID::tryParse( channelID, kind ) == false || maxCount < 1 || maxCount > ChatLimit::kMaxHistoryPage ||
                                            cursor.size() > static_cast<size_t>( ChatProtocol::kMaxCursorSize );
        if ( bInvalidHistoryRequest )
        {
            completeSimple( ChatMethod::History::kID, requestTag, ChatServiceResult::fail( OnlineError::kInvalidRequest ) );
            return;
        }
        if ( canReadChannel( accountID, channelID, kind ) == false )
        {
            completeSimple( ChatMethod::History::kID, requestTag, ChatResult::NotMember );
            return;
        }
        _store.submit( [channel = string( channelID ), from = string( cursor ), maxCount]( IServiceStoreConnection& connection )
        { return ChatStoreRun::readHistory( connection, channel, from, maxCount ); },
                       [this, accountID, requestTag]( ChatHistoryReadResult& read )
        { applyHistoryRead( accountID, requestTag, read._result, std::move( read._listMessage ), std::move( read._nextCursor ) ); } );
    }

    void ChatLogic::applyHistoryRead( AccountID readerID, uint64 requestTag, ChatServiceResult result, vector<ChatMessage>&& listMessage, string&& nextCursor )
    {
        if ( _dependencies._pBlockList != nullptr )
        {
            bool bUnknown = false;
            VectorUtil::removeIf( listMessage, [this, readerID, &bUnknown]( const ChatMessage& message )
            {
                if ( message._senderID == readerID )
                    return false;
                const AccountBlockState state = _dependencies._pBlockList->queryBlock( readerID, message._senderID );
                bUnknown                      = bUnknown || state == AccountBlockState::Unknown;
                return state != AccountBlockState::NotBlocked;
            } ); // 쪽은 짧아질 수 있다 — 다음 쪽 커서는 읽은 그대로다
            if ( bUnknown )
            {
                // 관계를 아직 읽지 않았다. 걸러 낸 쪽을 주면 커서가 넘어가 막지 않은 사람의 글을 영영 못 본다 — 다시 묻게 한다
                result = ChatServiceResult::fail( OnlineError::kUnavailable );
                listMessage.clear();
                nextCursor.clear();
            }
        }
        ChatCompletion completion;
        completion._method      = ChatMethod::History::kID;
        completion._requestTag  = requestTag;
        completion._result      = result;
        completion._listHistory = std::move( listMessage );
        completion._nextCursor  = std::move( nextCursor );
        _completionBuffer.push( std::move( completion ) );
    }

    bool ChatLogic::canReadChannel( AccountID accountID, string_view channelID, ChatChannelKind kind ) const
    {
        if ( kind == ChatChannelKind::Whisper )
            return isWhisperParticipant( accountID, channelID );
        const auto memberIt = _mapAccountToMember.find( accountID );
        if ( memberIt == _mapAccountToMember.end() )
            return false;
        const vector<string>& listChannel = memberIt->second._listChannel;
        return VectorUtil::contains( listChannel, channelID );
    }

    void ChatLogic::reportMessage( AccountID accountID, const ChatReportRequest& request, UnixMilliseconds now, uint64 requestTag )
    {
        ChatChannelKind kind           = ChatChannelKind::World;
        const bool      bInvalidReport = ChatChannelID::tryParse( request._channelID, kind ) == false || request._sent.count() < 0 ||
                                    ServiceReportStore::isValidCode( request._reason, ChatLimit::kMaxReasonSize ) == false;
        if ( bInvalidReport )
        {
            completeSimple( ChatMethod::Report::kID, requestTag, ChatServiceResult::fail( OnlineError::kInvalidRequest ) );
            return;
        }
        if ( canReadChannel( accountID, request._channelID, kind ) == false )
        {
            completeSimple( ChatMethod::Report::kID, requestTag, ChatResult::NotMember );
            return;
        }
        Duration retryAfter;
        if ( _reportGuard.tryConsume( accountID, now, retryAfter ) == false )
        {
            completeSimple( ChatMethod::Report::kID, requestTag, ChatResult::RateLimited, retryAfter );
            return;
        }
        ++_reportSequence;
        const uint64 uniqueID = ( _dependencies._serverID << 32 ) | _reportSequence;
        _store.submit( [request, accountID, uniqueID, now, contextCount = _settings._reportContextCount]( IServiceStoreConnection& connection )
        { return ChatStoreRun::writeReport( connection, request, accountID, uniqueID, now, contextCount ); },
                       [this, requestTag]( ChatServiceResult result )
        { applyReport( requestTag, result ); } );
    }

    void ChatLogic::applyReport( uint64 requestTag, ChatServiceResult result )
    {
        completeSimple( ChatMethod::Report::kID, requestTag, result );
    }
} // namespace sw

namespace sw
{
    const ServiceRecordTable<ChatMessage>& ChatLogic::getHistoryTable()
    {
        static const ServiceRecordTable<ChatMessage> s_table{ "chat_history" };
        return s_table;
    }

    const ServiceIndexTable& ChatLogic::getHistoryIndexTable()
    {
        static const ServiceIndexTable s_table{ "chat_history_expiry" };
        return s_table;
    }

    const ServiceIndexTable& ChatLogic::getSenderTable()
    {
        static const ServiceIndexTable s_table{ "chat_history_sender" };
        return s_table;
    }

    const ServiceIndexTable& ChatLogic::getSenderIndexTable()
    {
        static const ServiceIndexTable s_table{ "chat_history_sender_expiry" };
        return s_table;
    }
} // namespace sw

#include "ChatLogic.cpp.gen.inl"
