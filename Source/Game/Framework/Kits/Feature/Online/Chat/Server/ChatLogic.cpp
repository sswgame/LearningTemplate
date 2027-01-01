#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Server/ChatLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatProtocol.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include <algorithm>
#include <limits>

namespace sw
{
    namespace
    {
        /** @brief 기록(`chat_history`) 키 `<채널>/<보낸 시각 16진>.<서버>.<순번>` 입니다. 키 순서가 채널 안 시각 순서다. */
        constexpr utf8 kChatHistoryKeyLayout[] = "%s/%t.%x.%x";
        /** @brief 보낸 사람 색인(`chat_history_sender`) 키 `<보낸 사람 16진>/<보낸 시각 16진>/<기록 키>` 입니다. 탈퇴 정리가 `<보낸 사람>/` 로 열거한다. */
        constexpr utf8 kChatSenderKeyLayout[] = "%x/%t/%s";
        /** @brief 귓속말 참여자 색인(`chat_whisper_participant`) 키 `<참여자 16진>/<날짜 끝 16진>/<상대 16진>` 입니다. 탈퇴 정리가 `<참여자>/` 로 열거한다. */
        constexpr utf8 kChatWhisperParticipantKeyLayout[] = "%x/%t/%x";
        /** @brief 보낸 계정의 서버 전체 말하기 창 `chat/send/<계정 16진>` 입니다(휘발 저장소). 값은 창 안에서 센 수다. */
        constexpr utf8 kChatSendWindowKeyLayout[] = "chat/send/%x";
        /** @brief 신고한 계정의 서버 전체 신고 창 `chat/report/<계정 16진>` 입니다(휘발 저장소). */
        constexpr utf8 kChatReportWindowKeyLayout[] = "chat/report/%x";
        using ChatHistoryKey                        = ServiceKey<kChatHistoryKeyLayout>;
        using ChatSenderKey                         = ServiceKey<kChatSenderKeyLayout>;
        using ChatWhisperParticipantKey             = ServiceKey<kChatWhisperParticipantKeyLayout>;
        using ChatSendWindowKey                     = ServiceKey<kChatSendWindowKeyLayout>;
        using ChatReportWindowKey                   = ServiceKey<kChatReportWindowKeyLayout>;

        /** @brief 귓속말 채널 · 날짜가 참여자 색인에 남기는 쓰기입니다. 기록 쓰기와 백필이 같은 꼴로 모은다. */
        struct ChatWhisperIndexWrites
        {
            vector<string> _listParticipantKey{}; ///< 참여자 둘의 줄
            vector<string> _listExpiryKey{};      ///< 참여자 · 날짜마다 TTL 색인 줄(묶음 안에서 겹치지 않는다)

            size_t getWriteCount() const { return _listParticipantKey.size() + _listExpiryKey.size(); }

            static string makeExpiryKey( AccountID participantID, UnixMilliseconds dayEnd )
            {
                return ServiceTTLRule::makeTTLIndexKey( dayEnd, ChatWhisperParticipantKey::makePrefix( participantID ) );
            }

            /** @brief 채널 (@p low, @p high) 의 날짜 @p dayEnd 줄을 더하면 늘어날 쓰기 수입니다. */
            size_t countNewWrites( AccountID low, AccountID high, UnixMilliseconds dayEnd ) const
            {
                return 2 + ( VectorUtil::contains( _listExpiryKey, makeExpiryKey( low, dayEnd ) ) ? 0 : 1 ) + ( VectorUtil::contains( _listExpiryKey, makeExpiryKey( high, dayEnd ) ) ? 0 : 1 );
            }

            void add( AccountID low, AccountID high, UnixMilliseconds dayEnd )
            {
                _listParticipantKey.push_back( ChatWhisperParticipantKey{ low, dayEnd, high }.str() );
                _listParticipantKey.push_back( ChatWhisperParticipantKey{ high, dayEnd, low }.str() );
                VectorUtil::addUnique( _listExpiryKey, makeExpiryKey( low, dayEnd ) );
                VectorUtil::addUnique( _listExpiryKey, makeExpiryKey( high, dayEnd ) );
            }

            /** @brief 줄을 조건 없이 덮어씁니다(서버 여럿 · 백필이 같은 줄을 넣어도 한 줄이다). */
            void stage( ServiceTransaction& inoutTransaction ) const
            {
                for ( const string& participantKey : _listParticipantKey )
                {
                    inoutTransaction.put( ChatLogic::getWhisperParticipantTable(), participantKey, ServiceRecord::kAnyVersion );
                }
                for ( const string& expiryKey : _listExpiryKey )
                {
                    inoutTransaction.put( ChatLogic::getWhisperParticipantIndexTable(), expiryKey, ServiceRecord::kAnyVersion );
                }
            }
        };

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
            static constexpr Duration kIndexDay = Duration::fromDays( 1 ); ///< TTL 색인 줄 하나가 맡는 날짜 폭
            /// 함께 맡겨 두는 기록 묶음 수. 묶음 하나가 기록 31 개쯤이라 하나씩이면 틱마다 31 개가 끝이고, 넘친 기록은 버려진다
            static constexpr int32 kMaxHistoryWritesInFlight = 4;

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

            /** @brief 채널 · 날짜의 TTL 색인 키입니다. 시각은 날짜의 끝이라 그 줄이 기간을 넘기면 그 날짜의 기록이 모두 기간을 넘겼다. 채널 id 에 '/' 가 들면 없음이다. */
            static optional<string> makeGroupIndexKey( string_view channelID, UnixMilliseconds sent )
            {
                const optional<string> historyPrefix = ChatHistoryKey::tryMakePrefix( channelID );
                if ( historyPrefix.has_value() == false )
                    return nullopt;
                return ServiceTTLRule::makeTTLIndexKey( getDayEnd( sent ), *historyPrefix );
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

            static constexpr const utf8* kReportScope = "chat.report"; ///< 신고의 멱등 기록 범위(`ServiceIdempotency`). 주인은 신고자다

            static bool isClientJoinable( ChatChannelType type ) { return type == ChatChannelType::World || type == ChatChannelType::Custom; }

            /** @brief 클라이언트가 들어가고 나가는 채널 id 를 검사합니다. 읽지 못하는 id 는 잘못된 요청, 클라이언트가 드나들 수 없는 종류는 `NotJoinable` 이고, 받으면 nullopt 입니다. */
            static optional<ChatServiceResult> validateClientChannel( string_view channelID )
            {
                ChatChannelType type = ChatChannelType::World;
                if ( ChatChannelID::tryParse( channelID, type ) == false )
                    return ChatServiceResult::fail( OnlineError::kInvalidRequest );
                if ( isClientJoinable( type ) == false )
                    return ChatServiceResult( ChatResult::NotJoinable );
                return nullopt;
            }

            static uint16 toMethod( bool bWhisper ) { return bWhisper ? ChatProtocol::Table::getIDOf<ChatWhisperMethod>() : ChatProtocol::Table::getIDOf<ChatSendMethod>(); }

            /** @brief 참여자 색인 키에서 날짜 끝을 읽습니다(TTL 쓸기). */
            [[nodiscard]] static bool readParticipantTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                AccountID participantID = kInvalidAccountID;
                AccountID counterpartID = kInvalidAccountID;
                return ChatWhisperParticipantKey::tryParse( record._key, participantID, outTime, counterpartID );
            }

            static constexpr const utf8* kParticipantBackfillJobID           = "chat.whisper_participant_backfill";
            static constexpr const utf8* kParticipantBackfillKey             = "whisper_participant";
            static constexpr Duration    kParticipantBackfillInterval        = Duration::fromSeconds( 10 * constant::time::kSecondsPerMinute ); ///< 저장소 문제로 멈추면 다음 회차가 잇는다
            static constexpr int32       kParticipantBackfillChannelsPerPage = ( ServiceTransaction::kMaxWriteCount - 1 ) / 4;                  ///< 채널마다 쓰기 넷(참여자 줄 둘 · TTL 색인 줄 둘)까지, 진행 줄 하나

            /** @brief 채팅 키트의 백필 진행 표입니다(`ServiceBackfillRecord`). 키는 백필 이름이다. */
            static const ServiceRecordTable<ServiceBackfillRecord>& getBackfillTable()
            {
                static const ServiceRecordTable<ServiceBackfillRecord> s_table{ "chat_backfill" };
                return s_table;
            }
        };

        /**
         * @brief 참여자 색인보다 먼저 쓴 귓속말 채널을 한 쪽 훑어 색인 줄을 넣습니다.
         * @details 채널마다 첫 기록 하나로 채널을 찾고 마지막 기록 하나로 날짜를 정한 뒤, 그 채널의 마지막 키 뒤로 건너뛴다(채널 수만큼 읽는다).
         *          날짜가 마지막 기록이라 줄은 채널 기록이 다 지워질 때까지 남는다.
         */
        class ChatWhisperParticipantBackfillStep final : public ServiceBackfillRecord::IStep
        {
        public:
            [[nodiscard]] ServiceStoreResult runPage( IServiceStoreConnection& connection, string_view cursor, int32 maxCount, ServiceTransaction& inoutTransaction,
                                                      ServiceBackfillRecord::IStep::Page& outPage ) override
            {
                const string           whisperPrefix = ChatChannelID::makeWhisperPrefix();
                string                 next( cursor );
                ChatWhisperIndexWrites writes;
                outPage._bHasMore = true;
                while ( outPage._scannedCount < maxCount )
                {
                    vector<ServiceRecord>    listFirst;
                    const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, ChatLogic::getHistoryTable(), whisperPrefix, next, 1, SortOrder::Ascending, listFirst )._result;
                    if ( listed != ServiceStoreResult::Ok )
                        return listed;
                    if ( listFirst.empty() )
                    {
                        outPage._bHasMore = false;
                        break;
                    }
                    ChatHistoryKeyParts parts;
                    AccountID           low  = kInvalidAccountID;
                    AccountID           high = kInvalidAccountID;
                    if ( parts.tryParse( listFirst[0]._key ) == false || ChatChannelID::tryParseWhisper( parts._channelID, low, high ) == false )
                    {
                        next = listFirst[0]._key; // 기록 키 모양이 아닌 줄은 건너뛴다
                        continue;
                    }
                    // 읽은 채널 id 는 '/' 앞까지라 접두 · 끝 키를 늘 만든다
                    const optional<string>         channelPrefix = ChatHistoryKey::tryMakePrefix( parts._channelID );
                    const optional<ChatHistoryKey> channelEnd    = ChatHistoryKey::tryMake( parts._channelID, UnixMilliseconds{ std::numeric_limits<int64>::max() },
                                                                                            std::numeric_limits<uint64>::max(), std::numeric_limits<uint64>::max() );
                    if ( channelPrefix.has_value() == false || channelEnd.has_value() == false )
                        return ServiceStoreResult::Invalid;
                    vector<ServiceRecord>    listLast;
                    const ServiceStoreResult lastListed =
                        ServiceRecordReader::readPage( connection, ChatLogic::getHistoryTable(), *channelPrefix, "", 1, SortOrder::Descending, listLast )._result;
                    if ( lastListed != ServiceStoreResult::Ok )
                        return lastListed;
                    ChatHistoryKeyParts lastParts;
                    const bool          bLastRead = listLast.empty() == false && lastParts.tryParse( listLast[0]._key );
                    writes.add( low, high, ChatLogicInternal::getDayEnd( bLastRead ? lastParts._sent : parts._sent ) );
                    ++outPage._scannedCount;
                    next = channelEnd->str();
                }
                writes.stage( inoutTransaction );
                outPage._nextCursor = std::move( next );
                return ServiceStoreResult::Ok;
            }
        };

        /** @brief 제재 상태 읽기가 완료로 넘기는 값입니다. */
        struct ChatSanctionResult
        {
            ServiceSanctionState _state{};
            uint8                _bReadOk{ SW_FALSE };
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
        struct ChatStoreJobs
        {
            static ChatSanctionResult readSanction( IServiceStoreConnection& connection, AccountID accountID )
            {
                ChatSanctionResult       read;
                const ServiceStoreResult result = ServiceSanctionStore::readState( connection, accountID, read._state );
                if ( result != ServiceStoreResult::Ok )
                    return read;
                read._bReadOk = SW_TRUE;
                return read;
            }

            /**
             * @brief 쌓인 기록과 아직 이 서버가 넣지 않은 TTL 색인 줄을 한 트랜잭션으로 씁니다. 색인 줄은 조건 없이 덮어쓴다(서버 여럿이 같은 줄을 넣어도 된다).
             * @details 기록마다 보낸 사람 색인 줄과, 묶음 안의 보낸 사람 · 날짜마다 그 TTL 색인 줄, 새 귓속말 채널 · 날짜의 참여자 색인 줄을 함께 넣는다.
             *          탈퇴 정리가 계정의 기록과 귓속말 채널을 찾는다(쓰기 수는 `update` 가 묶음을 자를 때 잰다).
             */
            static ChatHistoryWriteResult writeHistory( IServiceStoreConnection& connection, const vector<ChatMessage>& listMessage, const vector<string>& listIndexKey,
                                                        const ChatWhisperIndexWrites& whisperWrites )
            {
                ChatHistoryWriteResult write;
                ServiceTransaction     transaction;
                vector<string>         listSenderIndexKey;
                for ( const ChatMessage& message : listMessage )
                {
                    const optional<ChatHistoryKey> historyKey = ChatHistoryKey::tryMake( message._channelID, message._sent, message._serverID, message._sequence );
                    if ( historyKey.has_value() == false || transaction.tryPut( ChatLogic::getHistoryTable(), historyKey->view(), message ) == false )
                    {
                        ++write._rejectedCount; // 채널 id 가 키 모양 밖이거나 표가 오류 로그를 남겼다. 이 기록만 빼고 나머지는 쓴다
                        continue;
                    }
                    if ( message._senderID == kInvalidAccountID )
                        continue; // 시스템 메시지다
                    transaction.put( ChatLogic::getSenderTable(), ChatSenderKey{ message._senderID, message._sent, historyKey->view() }.view() );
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
                whisperWrites.stage( transaction );
                const bool bCommitted = transaction.isEmpty() || ServiceCommitRunner::commitOnce( connection, transaction ) == ServiceStoreResult::Ok;
                write._bCommitted     = bCommitted ? SW_TRUE : SW_FALSE;
                return write;
            }

            /** @brief 기록을 최근 것부터 읽습니다. 커서는 앞 응답의 마지막 키이며 그보다 이전 기록부터 읽습니다. 손상된 영속 기록은 건너뛰지 않고 이 읽기를 실패로 돌려준다. */
            static ChatHistoryReadResult readHistory( IServiceStoreConnection& connection, const string& channelID, const string& cursor, int32 maxCount )
            {
                ChatHistoryReadResult  read;
                const optional<string> historyPrefix = ChatHistoryKey::tryMakePrefix( channelID );
                if ( historyPrefix.has_value() == false )
                {
                    read._result = ChatServiceResult::fail( OnlineError::kInvalidRequest ); // '/' 든 채널 id 의 접두는 다른 채널의 기록까지 고른다
                    return read;
                }
                vector<ServiceRecord> listRecord;
                if ( ServiceRecordReader::readPage( connection, ChatLogic::getHistoryTable(), *historyPrefix, cursor, maxCount, SortOrder::Descending, listRecord )._result !=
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
                const optional<ChatHistoryKey> messageKey    = ChatHistoryKey::tryMake( request._channelID, request._sent, request._serverID, request._sequence );
                const optional<ChatHistoryKey> cursorKey     = ChatHistoryKey::tryMake( request._channelID, request._sent, request._serverID, static_cast<uint64>( request._sequence ) + 1 );
                const optional<string>         historyPrefix = ChatHistoryKey::tryMakePrefix( request._channelID );
                const bool                     bKeysMade     = messageKey.has_value() && cursorKey.has_value() && historyPrefix.has_value();
                if ( bKeysMade == false )
                    return ChatServiceResult::fail( OnlineError::kInvalidRequest ); // 신고 요청의 채널 id 는 바깥 입력이다
                vector<ServiceRecord> listRecord;
                if ( ServiceRecordReader::readPage( connection, ChatLogic::getHistoryTable(), *historyPrefix, cursorKey->view(), contextCount, SortOrder::Descending, listRecord )._result !=
                     ServiceStoreResult::Ok )
                    return ChatServiceResult::fail( OnlineError::kUnavailable );
                if ( listRecord.empty() || listRecord.front()._key != messageKey->str() )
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
                // 같은 신고자가 같은 메시지를 다시 내면(응답을 잃은 재시도 포함) 열린 신고를 하나 더 쌓지 않고 Ok 로 답한다. 메시지 id 를 멱등 키로 신고와 같은 트랜잭션에 넣는다.
                // 키 아래 64 비트는 서버 id 를 32 비트로 보고(서버가 낸 id 와 같은 약속) 순번과 합친다. 겹쳐도 그 신고자 자기 신고만 하나로 접힌다. 속도 창은 이미 셌다.
                const NetIdempotencyKey                     messageID{ static_cast<uint64>( request._sent.count() ), ( request._serverID << 32 ) | request._sequence };
                const ServiceIdempotency::IdempotentRequest idempotent{ reporterID, ChatLogicInternal::kReportScope, messageID, Hasher{}.add( request._channelID, TextCase::Exact ).finish() };
                return ServiceCommitRunner::run<ChatServiceResult>( connection, "Chat.Report", [&]( ServiceCommitAttempt& attempt ) -> optional<ChatServiceResult>
                {
                    vector<uint8>            listReply;
                    const ServiceStoreResult found = ServiceIdempotency::findReply( attempt, idempotent, listReply );
                    if ( found == ServiceStoreResult::Ok )
                        return ChatServiceResult( ChatResult::Ok ); // 이미 낸 신고다
                    if ( found == ServiceStoreResult::Invalid )
                        return ChatServiceResult::fail( OnlineError::kInvalidRequest ); // 같은 메시지 id 를 다른 채널로 보냈다
                    if ( found != ServiceStoreResult::NotFound )
                        return ChatServiceResult::fail( OnlineError::kUnavailable );
                    ServiceTransaction transaction;
                    if ( ServiceReportStore::stageOpen( transaction, report, uniqueID ) == false )
                        return ChatServiceResult::fail( OnlineError::kInvalidRequest );
                    const ServiceStoreResult committed = ServiceIdempotency::commit( attempt, transaction, idempotent, now, vector<uint8>{ static_cast<uint8>( ChatResult::Ok ) } );
                    if ( committed == ServiceStoreResult::Conflict )
                        return nullopt; // 같은 신고가 그사이 커밋됐으면 다음 시도의 findReply 가 찾는다
                    if ( committed == ServiceStoreResult::Ok )
                        return ChatServiceResult( ChatResult::Ok );
                    return ChatServiceResult::fail( OnlineError::kUnavailable );
                } );
            }
        };

        /** @brief 색인보다 먼저 쓴 기록의 색인 키입니다(백필). 쓰는 쪽과 같은 채널 · 날짜 줄이라 겹쳐 넣어도 한 줄이다. */
        class ChatHistoryBackfillSource final : public IServiceTTLBackfillSource
        {
        public:
            [[nodiscard]] bool tryMakeIndexKey( IServiceStoreConnection& /*connection*/, const ServiceRecord& record, string& outIndexKey ) const override
            {
                ChatHistoryKeyParts parts;
                if ( parts.tryParse( record._key ) == false )
                    return false;
                optional<string> indexKey = ChatLogicInternal::makeGroupIndexKey( parts._channelID, parts._sent );
                if ( indexKey.has_value() == false )
                    return false;
                outIndexKey = std::move( *indexKey );
                return true;
            }
        };
    } // namespace

    ChatLogic::ChatLogic()
        : _mapAccountToMember{}
        , _mapChannelToMember{}
        , _listHistoryQueue{}
        , _completionBuffer{}
        , _deliveryBuffer{}
        , _busTopicBuffer{}
        , _wordFilter{}
        , _spamGuard{}
        , _rateWindow{}
        , _settings{}
        , _dependencies{}
        , _presenceFinds{}
        , _serverTopic{}
        , _sequence{ 0 }
        , _reportSequence{ 0 }
        , _store{}
        , _participantBackfill{}
        , _uniqueIndexedGroupKeys{}
        , _indexedDayEnd{}
        , _historyWriteCount{ 0 }
        , _droppedHistoryCount{ 0 }
        , _deletedAccountQueue{}
    {
    }

    ChatLogic::~ChatLogic()
    {
        shutdown();
    }

    bool ChatLogic::initialize( const Dependencies& dependencies, const Desc& settings )
    {
        const bool bDependenciesSet = dependencies._pStore != nullptr && dependencies._pDirectory != nullptr && dependencies._pScheduler != nullptr;
        if ( bDependenciesSet == false )
        {
            SW_LOG_ERROR_ID( "ChatLogic.ChatLogicNeedsServiceStore", "ChatLogic needs a service store, an account directory and a scheduler" );
            return false;
        }
        if ( dependencies._pRouter == nullptr )
        {
            SW_LOG_ERROR_ID( "ChatLogic.ChatLogicNeedsCache", "ChatLogic 은 말하기 · 신고 한도를 서버 전체로 세는 캐시 라우터가 있어야 선다" );
            return false;
        }
        if ( settings._spam.isComplete() == false )
        {
            SW_LOG_ERROR_ID( "ChatLogic.ChatLogicNoSpamLimit", "ChatLogic needs the spam limits (_spam in the chat kit settings)" );
            return false;
        }
        const bool bReportContextOk = 0 < settings._reportContextCount && settings._reportContextCount <= ServiceReportConstant::kMaxLineCount;
        const bool bReportRateOk    = settings.getReportLimit().isValid() && settings._sanctionCache > Duration::zero();
        const bool bQueueOk         = settings._maxQueuedHistory > 0 && settings._maxPendingSendPerMember > 0 && settings._pendingSendRetryAfter > Duration::zero();
        const bool bLimitsOk        = settings._maxChannelPerMember > 0 && bReportContextOk && bReportRateOk && bQueueOk;
        if ( bLimitsOk == false )
        {
            SW_LOG_ERROR_ID( "ChatLogic.ChatLogicNoLimits", "ChatLogic needs _maxChannelPerMember above zero (%#), _reportContextCount in 1..%# (%#), _reportBurst of at least 2 (%#), and _reportRefillInterval (%#), _sanctionCache (%#) above zero from the chat kit settings",
                             settings._maxChannelPerMember, static_cast<int32>( ServiceReportConstant::kMaxLineCount ), settings._reportContextCount, settings._reportBurst, settings._reportRefillInterval.toMilliseconds(),
                             settings._sanctionCache.toMilliseconds() );
            return false;
        }
        _dependencies = dependencies;
        _store.linkStore( dependencies._pStore );
        _presenceFinds.link( dependencies._pBus != nullptr ? dependencies._pPresence : nullptr ); // 버스가 없으면 다른 서버로 보낼 길이 없다
        _settings    = settings;
        _serverTopic = ChatProtocol::kServerTopic.makeTopic( ServiceKeyUtil::makeHex64( dependencies._serverID ) );
        // 정규화(건너뛸 글자)는 금칙어 거르개와 도배 방지기가 함께 쓴다 — 데이터라 없으면 서비스가 서지 않는다.
        ChatTextNormalizer normalizer;
        if ( normalizer.loadFromFile( settings._ignoredCharactersPath ) == false )
            return false;
        _spamGuard.initialize( settings._spam, normalizer );
        _rateWindow.initialize( *dependencies._pRouter );
        // 금칙어 파일을 고른 서버가 그것을 못 읽으면 서지 않는다 - 예전에는 경고만 남기고 거르지 않은 채 열렸다(fail-open). 거르지 않으려면 옵션을 'none' 으로 밝힌다.
        if ( settings._bannedWordsPath.empty() == false && _wordFilter.loadFromFile( settings._bannedWordsPath, settings._filterMode, normalizer ) == false )
        {
            SW_LOG_ERROR_ID( "ChatLogic.ChatLogicBannedWordFile", "ChatLogic: banned word file '%#' could not be read - the chat service does not start (leave _bannedWordsFile empty to run unfiltered)", settings._bannedWordsPath.str() );
            return false;
        }
        // 참여자 색인 백필이 끝나야 탈퇴 정리가 귓속말 채널을 지운다. 회차를 차지한 서버 하나가 돈다
        if ( _participantBackfill.initialize( *dependencies._pScheduler, ChatLogicInternal::kParticipantBackfillJobID, ChatLogicInternal::kParticipantBackfillInterval ) == false )
            return false;
        if ( dependencies._pBus != nullptr )
        {
            _busTopicBuffer.push( ServerBusTopicChange{ _serverTopic, SW_TRUE } );                                            // 다른 서버가 보낸 귓속말을 받는다
            _busTopicBuffer.push( ServerBusTopicChange{ string( ServiceSanctionStore::kChangedTopic.getName() ), SW_TRUE } ); // GM 이 제재를 바꿨을 때 받는다. 자기 서버가 낸 것도 포함한다
            _busTopicBuffer.push( ServerBusTopicChange{ string( ChatProtocol::kMemberRemovalTopic.getName() ), SW_TRUE } );   // 다른 서버가 그룹 채널에서 뺀 계정을 이 서버의 멤버에서도 뺀다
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
        _rateWindow.shutdown(); // 저장 완료가 말하기를 처리하며 창을 셀 수 있어 저장 작업을 회수한 뒤에 뗀다. 기다리던 셈의 말하기는 답 없이 버린다
        _mapAccountToMember.clear();
        _mapChannelToMember.clear();
        _listHistoryQueue.clear();
        _participantBackfill.shutdown();
        _dependencies = Dependencies{};
        _store.linkStore( nullptr );
    }

    ChatLogic::Member* ChatLogic::ensureMember( AccountID accountID, UnixMilliseconds now )
    {
        const auto memberIt = _mapAccountToMember.find( accountID );
        if ( memberIt != _mapAccountToMember.end() )
            return &memberIt->second;
        AccountIdentity identity;
        if ( _dependencies._pDirectory == nullptr || _dependencies._pDirectory->tryGetIdentity( accountID, identity ) == false )
            return nullptr; // 이 서버에 접속하지 않은 계정이다. 호스트가 인증했다면 생기지 않는다
        Member& member      = _mapAccountToMember[accountID];
        member._displayName = identity._displayName;
        startSanctionRead( accountID, member, now );
        return &member;
    }

    bool ChatLogic::isSanctionFresh( const Member& member, UnixMilliseconds now ) const
    {
        return member._sanctionRead.has_value() && now - *member._sanctionRead < _settings._sanctionCache;
    }

    void ChatLogic::startSanctionRead( AccountID accountID, Member& member, UnixMilliseconds now )
    {
        if ( member._bSanctionReading == SW_TRUE )
            return;
        member._bSanctionReading = SW_TRUE;
        _store.submit( [accountID]( IServiceStoreConnection& connection )
        { return ChatStoreJobs::readSanction( connection, accountID ); },
                       [this, accountID, now]( const ChatSanctionResult& read )
        { applySanction( accountID, read._state, read._bReadOk == SW_TRUE, now ); } );
    }

    void ChatLogic::applySanction( AccountID accountID, const ServiceSanctionState& state, bool bReadOk, UnixMilliseconds now )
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
            member._sanction     = state;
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

    void ChatLogic::invalidateSanctionCache( AccountID accountID )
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
        unordered_set<AccountID>& uniqueMember = _mapChannelToMember[channelID];
        uniqueMember.insert( accountID );
        if ( uniqueMember.size() == 1 && _dependencies._pBus != nullptr )
            _busTopicBuffer.push( ServerBusTopicChange{ ChatProtocol::makeChannelTopic( channelID ), SW_TRUE } );
    }

    void ChatLogic::removeLocalMember( AccountID accountID, Member& member, const string& channelID )
    {
        VectorUtil::removeValue( member._listChannel, channelID );
        const auto channelIt = _mapChannelToMember.find( channelID );
        if ( channelIt == _mapChannelToMember.end() )
            return;
        const bool bRemoved = channelIt->second.erase( accountID ) > 0;
        if ( bRemoved == false || channelIt->second.empty() == false )
            return;
        _mapChannelToMember.erase( channelIt );
        if ( _dependencies._pBus != nullptr )
            _busTopicBuffer.push( ServerBusTopicChange{ ChatProtocol::makeChannelTopic( channelID ), SW_FALSE } );
    }

    ChatServiceResult ChatLogic::addMember( AccountID accountID, string_view channelID, UnixMilliseconds now )
    {
        ChatChannelType type = ChatChannelType::World;
        if ( ChatChannelID::tryParse( channelID, type ) == false || type == ChatChannelType::Whisper )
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
        (void)ChatProtocol::kMemberRemovalTopic.publish( *_dependencies._pBus, removal ); // 실패는 발행이 로그에 남겼다 — 그 서버의 멤버는 계정이 떠날 때 빠진다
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
        const optional<ChatServiceResult> channelError = ChatLogicInternal::validateClientChannel( channelID );
        completeSimple( ChatProtocol::Table::getIDOf<ChatJoinMethod>(), requestTag, channelError.has_value() ? *channelError : addMember( accountID, channelID, now ) );
    }

    void ChatLogic::leaveChannel( AccountID accountID, string_view channelID, uint64 requestTag )
    {
        const optional<ChatServiceResult> channelError = ChatLogicInternal::validateClientChannel( channelID );
        if ( channelError.has_value() )
        {
            completeSimple( ChatProtocol::Table::getIDOf<ChatLeaveMethod>(), requestTag, *channelError );
            return;
        }
        removeMember( accountID, channelID );
        completeSimple( ChatProtocol::Table::getIDOf<ChatLeaveMethod>(), requestTag, ChatResult::Ok );
    }

    void ChatLogic::sendMessage( AccountID accountID, string_view channelID, string_view text, UnixMilliseconds now, uint64 requestTag )
    {
        submitSend( accountID, PendingSend{ string( channelID ), string( text ), requestTag, now, kInvalidAccountID } );
    }

    void ChatLogic::sendWhisper( AccountID accountID, AccountID recipientID, string_view text, UnixMilliseconds now, uint64 requestTag )
    {
        if ( recipientID == kInvalidAccountID || recipientID == accountID )
        {
            completeSimple( ChatProtocol::Table::getIDOf<ChatWhisperMethod>(), requestTag, ChatServiceResult::fail( OnlineError::kInvalidRequest ) );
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
                completeSimple( method, send._requestTag, ChatResult::RateLimited, _settings._pendingSendRetryAfter );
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

    ChatServiceResult ChatLogic::acceptText( AccountID accountID, const Member& member, string_view channelID, string_view text, UnixMilliseconds now, Duration& outRetryAfter )
    {
        outRetryAfter = Duration::zero();
        if ( text.empty() || text.size() > static_cast<size_t>( ChatLimit::kMaxTextSize ) )
            return ChatServiceResult::fail( OnlineError::kInvalidRequest );
        // 전체 금지, 이 서버 범위 금지, 이 대화방(채널 포함) 금지 가운데 가장 늦게 끝나는 것이다. 귓속말은 서버 · 전체 금지만 걸린다
        const ServiceKey<kServiceServerScopeFormat> serverScope{ _dependencies._serverID };
        UnixMilliseconds                            muteUntil = ServiceSanctionStore::getScopedUntil( member._sanction, ServiceScopedSanctionType::ChatMute, channelID, serverScope.view(), now );
        if ( ServiceSanctionStore::isActive( member._sanction, ServiceSanctionType::ChatMute, now ) && muteUntil < member._sanction._arrUntilByType[ServiceSanctionType::ChatMute] )
            muteUntil = member._sanction._arrUntilByType[ServiceSanctionType::ChatMute];
        if ( muteUntil.count() != 0 )
        {
            outRetryAfter = muteUntil - now;
            return ChatResult::Muted;
        }
        if ( _spamGuard.acceptRepeat( accountID, text, now ) == false )
        {
            outRetryAfter = _settings._spam._repeatSpan;
            return ChatResult::Repeated;
        }
        return ChatResult::Ok;
    }

    void ChatLogic::processSend( AccountID accountID, const Member& member, const PendingSend& send )
    {
        const bool      bWhisper = send._recipientID != kInvalidAccountID;
        const uint16    method   = ChatLogicInternal::toMethod( bWhisper );
        ChatChannelType type     = ChatChannelType::Whisper;
        if ( bWhisper == false )
        {
            const bool bMember = VectorUtil::contains( member._listChannel, send._channelID );
            if ( ChatChannelID::tryParse( send._channelID, type ) == false || bMember == false )
            {
                completeSimple( method, send._requestTag, ChatResult::NotMember );
                return;
            }
        }
        Duration                retryAfter;
        const ChatServiceResult accepted = acceptText( accountID, member, send._channelID, send._text, send._now, retryAfter );
        if ( accepted != ChatResult::Ok )
        {
            completeSimple( method, send._requestTag, accepted, retryAfter );
            return;
        }
        // 금칙어로 거절될 글도 센다. 걸러 낼 글을 거듭 보내 한도를 비껴가지 못한다. 한 계정의 셈은 맡긴 차례대로 답이 와 말하기 순서가 그대로다.
        _rateWindow.record( ChatSendWindowKey{ accountID }.view(), _settings._spam.getRateLimit(), [this, accountID, send]( const SharedWindowDecision& windowReply )
        { finishSend( accountID, send, windowReply ); } );
    }

    void ChatLogic::completeRejected( uint16 method, uint64 requestTag, const SharedWindowDecision& windowReply )
    {
        if ( windowReply._result == SharedWindowResult::OverLimit )
            completeSimple( method, requestTag, ChatResult::RateLimited, windowReply._retryAfter );
        else
            completeSimple( method, requestTag, ChatServiceResult::fail( windowReply.getError() ) ); // 세지 못했다. 받아 주지 않는다
    }

    void ChatLogic::finishSend( AccountID accountID, const PendingSend& send, const SharedWindowDecision& windowReply )
    {
        const bool   bWhisper = send._recipientID != kInvalidAccountID;
        const uint16 method   = ChatLogicInternal::toMethod( bWhisper );
        if ( windowReply.isAllowed() == false )
        {
            completeRejected( method, send._requestTag, windowReply );
            return;
        }
        const auto memberIt = _mapAccountToMember.find( accountID );
        if ( memberIt == _mapAccountToMember.end() )
        {
            completeSimple( method, send._requestTag, ChatServiceResult::fail( OnlineError::kUnavailable ) ); // 셈을 기다리는 사이 떠났다
            return;
        }
        const Member&   member     = memberIt->second;
        ChatChannelType type       = ChatChannelType::Whisper;
        const bool      bInChannel = bWhisper || ( ChatChannelID::tryParse( send._channelID, type ) && VectorUtil::contains( member._listChannel, send._channelID ) );
        if ( bInChannel == false )
        {
            completeSimple( method, send._requestTag, ChatResult::NotMember ); // 셈을 기다리는 사이 채널에서 빠졌다
            return;
        }
        if ( bWhisper )
        {
            // 내가 막은 상대에게는 보내지 않는다(답을 받지 못할 말이다). 상대가 나를 막은 것은 받는 쪽 서버가 거르고 여기서는 드러내지 않는다.
            const AccountBlockState selfState = IAccountBlockList::getReceiveState( _dependencies._pBlockList, accountID, send._recipientID );
            if ( selfState != AccountBlockState::NotBlocked )
            {
                const bool bUnknown = selfState == AccountBlockState::Unknown; // 로그인 직후라 내 관계를 아직 읽지 않았다. 다시 묻게 한다
                completeSimple( method, send._requestTag, bUnknown ? ChatServiceResult::fail( OnlineError::kUnavailable ) : ChatServiceResult{ ChatResult::TargetOffline } );
                return;
            }
        }
        string                 filtered;
        const ChatFilterResult filterResult = _wordFilter.apply( send._text, filtered );
        if ( filterResult == ChatFilterResult::Rejected )
        {
            completeSimple( method, send._requestTag, ChatResult::Rejected );
            return;
        }
        if ( filterResult == ChatFilterResult::InvalidText )
        {
            completeSimple( method, send._requestTag, ChatServiceResult::fail( OnlineError::kInvalidRequest ) );
            return;
        }

        ChatMessage message;
        message._channelID   = send._channelID;
        message._type        = type;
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
            publishMessage( ChatProtocol::kChannelTopic, message._channelID, message );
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
        const bool   bFinding   = _presenceFinds.submitFindByAccount( send._recipientID, accountID, [this, message = std::move( message ), requestTag]( const AccountPresenceResult& result ) mutable
        { handleWhisperPresenceResult( result, std::move( message ), requestTag ); } );
        if ( bFinding == false )
            completeSimple( method, requestTag, ChatResult::TargetOffline );
    }

    void ChatLogic::handleWhisperPresenceResult( const AccountPresenceResult& result, ChatMessage&& message, uint64 requestTag )
    {
        if ( result.isLookupFailed() )
        {
            completeSimple( ChatProtocol::Table::getIDOf<ChatWhisperMethod>(), requestTag, ChatServiceResult::fail( OnlineError::kUnavailable ) ); // 접속 여부를 모른다. 받는 사람이 없다고 답하지 않는다
            return;
        }
        if ( result.isOnline() == false || result._serverID == _dependencies._serverID )
        {
            completeSimple( ChatProtocol::Table::getIDOf<ChatWhisperMethod>(), requestTag, ChatResult::TargetOffline ); // 이 서버였다면 그사이 떠난 것이다
            return;
        }
        publishMessage( ChatProtocol::kServerTopic, ServiceKeyUtil::makeHex64( result._serverID ), message );
        queueHistory( message );
        completeMessage( ChatProtocol::Table::getIDOf<ChatWhisperMethod>(), requestTag, std::move( message ) ); // 받는 서버가 차단으로 버려도 보낸 사람에게는 보낸 것으로 보인다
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
        ChatDelivery delivery{ message, {} };
        delivery._listRecipientID.reserve( channelIt->second.size() );
        for ( const AccountID recipientID : channelIt->second )
        {
            if ( isLiveDeliveryAllowed( recipientID, message._senderID ) == false )
                continue; // 막은 사람의 채널 말은 받는 쪽에게 보이지 않는다. 반대로 내가 막은 사람이 내 말을 보는 것은 둔다 — 채널은 상대를 지목하지 않는 공개 방송이다
            delivery._listRecipientID.push_back( recipientID );
        }
        if ( delivery._listRecipientID.empty() == false )
            _deliveryBuffer.push( std::move( delivery ) );
    }

    void ChatLogic::deliverWhisperLocally( const ChatMessage& message )
    {
        if ( isLiveDeliveryAllowed( message._recipientID, message._senderID ) == false )
            return;
        _deliveryBuffer.push( ChatDelivery{ message, { message._recipientID } } );
    }

    bool ChatLogic::isLiveDeliveryAllowed( AccountID recipientID, AccountID senderID ) const
    {
        // 받는 사람의 관계를 아직 읽지 않았으면(Unknown) 실시간으로 보내지 않는다. 막은 사람의 말이 로그인 직후에 새지 않게 하고, 글은 기록에 남아 관계를 읽은 뒤 기록 읽기로 본다.
        return IAccountBlockList::getReceiveState( _dependencies._pBlockList, recipientID, senderID ) == AccountBlockState::NotBlocked;
    }

    void ChatLogic::handleBusMessage( const ServerBus& bus, const ServerBusMessage& busMessage )
    {
        if ( ServiceSanctionStore::kChangedTopic.matches( busMessage ) )
        {
            ServiceSanctionChanged changed;
            if ( ServiceSanctionStore::kChangedTopic.read( bus, busMessage, changed ) == ServerBusReadResult::Read )
                invalidateSanctionCache( changed._accountID ); // 못 읽으면 묵힘 시한 안에 다시 읽는다
            return;
        }
        if ( ChatProtocol::kMemberRemovalTopic.matches( busMessage ) )
        {
            ChatMemberRemoval removal;
            if ( ChatProtocol::kMemberRemovalTopic.read( bus, busMessage, removal ) == ServerBusReadResult::Read )
                removeMember( removal._accountID, removal._channelID ); // 자기 서버가 낸 것도 받는다 — 이미 뺐으면 아무것도 하지 않는다
            return;
        }
        ChatMessage               message;
        const bool                bChannelTopic = ChatProtocol::kChannelTopic.matches( busMessage );
        const ServerBusReadResult result        = bChannelTopic ? ChatProtocol::kChannelTopic.read( bus, busMessage, message ) : ChatProtocol::kServerTopic.read( bus, busMessage, message );
        if ( result != ServerBusReadResult::Read || message._serverID == _dependencies._serverID )
            return;
        if ( message._type == ChatChannelType::Whisper )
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
            ++_droppedHistoryCount; // 넘치는 동안 말마다 적으면 로그가 부하를 더한다. `update` 가 묶어 알린다
            _listHistoryQueue.pop_front();
        }
        _listHistoryQueue.push_back( message );
    }

    void ChatLogic::dropDeletedAccountHistory()
    {
        vector<AccountID> listDeletedAccount;
        _deletedAccountQueue.takeAll( listDeletedAccount );
        if ( listDeletedAccount.empty() )
            return;
        // 귓속말은 받은 쪽이 탈퇴해도 뺀다. 저장소 정리가 참여자인 귓속말 채널을 통째로 지우기 때문이다
        (void)VectorUtil::removeIf( _listHistoryQueue, [&listDeletedAccount]( const ChatMessage& message )
        {
            AccountID  low      = kInvalidAccountID;
            AccountID  high     = kInvalidAccountID;
            const bool bWhisper = ChatChannelID::tryParseWhisper( message._channelID, low, high );
            return VectorUtil::contains( listDeletedAccount, message._senderID ) ||
                   ( bWhisper && ( VectorUtil::contains( listDeletedAccount, low ) || VectorUtil::contains( listDeletedAccount, high ) ) );
        } );
    }

    void ChatLogic::update( UnixMilliseconds now )
    {
        if ( _participantBackfill.tryStart( _store, now ) )
        {
            _participantBackfill.start( _store, [rollout = _settings._backfillRollout, now]( IServiceStoreConnection& connection, ServiceBackfillReport& outReport )
            { return backfillWhisperParticipants( connection, rollout, now, outReport ); } );
        }
        if ( _droppedHistoryCount > 0 )
        {
            SW_LOG_WARNING_ID( "ChatLogic.ChatLogicChatHistoryQueue", "ChatLogic: chat history queue is full (%#) - dropped the oldest %# records", _settings._maxQueuedHistory, _droppedHistoryCount );
            _droppedHistoryCount = 0;
        }
        dropDeletedAccountHistory();
        if ( _store.hasStore() == false || _listHistoryQueue.empty() )
            return;
        const UnixMilliseconds dayEnd = ChatLogicInternal::getDayEnd( now );
        if ( dayEnd != _indexedDayEnd )
        {
            _uniqueIndexedGroupKeys.clear(); // 지난 날짜의 줄은 이미 넣었다. 늦게 온 지난 날짜 기록은 줄을 다시 넣어도 된다(덮어쓴다)
            _indexedDayEnd = dayEnd;
        }
        for ( int32 batch = _historyWriteCount; batch < ChatLogicInternal::kMaxHistoryWritesInFlight && _listHistoryQueue.empty() == false; ++batch )
        {
            submitHistoryBatch();
        }
    }

    void ChatLogic::submitHistoryBatch()
    {
        // 기록 하나는 쓰기 둘(기록 · 보낸 사람 색인), 이 서버가 아직 넣지 않은 채널 · 날짜는 색인 줄 하나, 묶음 안의 보낸 사람 · 날짜마다 그 TTL 색인 줄 하나가 더 든다.
        // 새 채널 · 날짜가 귓속말이면 참여자 색인 줄 둘과 그 TTL 색인 줄이 더 든다(`ChatWhisperIndexWrites::countNewWrites`). 합이 트랜잭션 상한을 넘지 않게 자른다.
        vector<string>         listIndexKey;
        vector<string>         listSenderIndexKey;
        ChatWhisperIndexWrites whisperWrites;
        size_t                 takeCount = 0;
        while ( takeCount < _listHistoryQueue.size() && takeCount < static_cast<size_t>( _settings._historyFlushMax ) )
        {
            const ChatMessage&     message      = _listHistoryQueue[takeCount];
            const optional<string> indexKey     = ChatLogicInternal::makeGroupIndexKey( message._channelID, message._sent ); // 없으면 `writeHistory` 도 그 기록을 뺀다
            const bool             bNewGroup    = indexKey.has_value() && _uniqueIndexedGroupKeys.count( *indexKey ) == 0 && VectorUtil::contains( listIndexKey, *indexKey ) == false;
            const string           senderKey    = message._senderID == kInvalidAccountID ? string() : ChatLogicInternal::makeSenderIndexKey( message._senderID, message._sent );
            const bool             bNewSender   = senderKey.empty() == false && VectorUtil::contains( listSenderIndexKey, senderKey ) == false;
            const UnixMilliseconds sentDayEnd   = ChatLogicInternal::getDayEnd( message._sent );
            AccountID              low          = kInvalidAccountID;
            AccountID              high         = kInvalidAccountID;
            const bool             bNewWhisper  = bNewGroup && ChatChannelID::tryParseWhisper( message._channelID, low, high );
            const size_t           whisperCount = bNewWhisper ? whisperWrites.countNewWrites( low, high, sentDayEnd ) : 0;
            const size_t           writeCount   = ( takeCount + 1 ) * 2 + listIndexKey.size() + listSenderIndexKey.size() + whisperWrites.getWriteCount() + ( bNewGroup ? 1 : 0 ) +
                                                  ( bNewSender ? 1 : 0 ) + whisperCount;
            if ( writeCount > static_cast<size_t>( ServiceTransaction::kMaxWriteCount ) )
                break;
            if ( bNewGroup )
                listIndexKey.push_back( *indexKey );
            if ( bNewSender )
                listSenderIndexKey.push_back( senderKey );
            if ( bNewWhisper )
                whisperWrites.add( low, high, sentDayEnd );
            ++takeCount;
        }
        vector<ChatMessage> listMessage;
        listMessage.reserve( takeCount );
        for ( size_t index = 0; index < takeCount; ++index )
        {
            listMessage.push_back( std::move( _listHistoryQueue.front() ) );
            _listHistoryQueue.pop_front();
        }
        ++_historyWriteCount;
        const int32 messageCount = static_cast<int32>( listMessage.size() );
        _store.submit( [listMessage = std::move( listMessage ), listIndexKey, whisperWrites = std::move( whisperWrites )]( IServiceStoreConnection& connection )
        { return ChatStoreJobs::writeHistory( connection, listMessage, listIndexKey, whisperWrites ); },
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

    ServiceTTLRule ChatLogic::makeWhisperParticipantTTLRule( Duration expireAfter )
    {
        // TTL 색인 백필은 없다. 색인보다 먼저 쓴 채널은 참여자 색인 백필(`backfillWhisperParticipants`)이 줄과 TTL 색인 줄을 함께 넣는다
        ServiceTTLRule rule;
        rule._table         = ChatLogic::getWhisperParticipantTable();
        rule._ttlIndexTable = ChatLogic::getWhisperParticipantIndexTable();
        rule._expireAfter   = expireAfter;
        rule._pfnReadTime   = &ChatLogicInternal::readParticipantTimeMs;
        return rule;
    }

    ServiceStoreResult ChatLogic::backfillWhisperParticipants( IServiceStoreConnection& connection, Duration rollout, UnixMilliseconds now, ServiceBackfillReport& outReport )
    {
        using Internal = ChatLogicInternal;
        ChatWhisperParticipantBackfillStep step;
        return ServiceBackfillRecord::runPage( connection, Internal::getBackfillTable(), Internal::kParticipantBackfillKey, kWhisperParticipantBackfillVersion, rollout,
                                               now, Internal::kParticipantBackfillChannelsPerPage, step, outReport );
    }

    ServiceStoreResult ChatLogic::deleteAccountWithQueue( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now ) const
    {
        _deletedAccountQueue.push( accountID ); // 저장소 정리가 Conflict 로 미뤄진 회차에도 대기열은 뺀다. 다시 부른 회차는 뺄 것이 없을 뿐이다
        return deleteAccount( connection, accountID, now );
    }

    ServiceStoreResult ChatLogic::deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds /*now*/ )
    {
        using Internal                  = ChatLogicInternal;
        bool                     bReady = false;
        const ServiceStoreResult ready  = ServiceBackfillRecord::readDone( connection, Internal::getBackfillTable(), Internal::kParticipantBackfillKey, kWhisperParticipantBackfillVersion, bReady );
        if ( ready != ServiceStoreResult::Ok )
            return ready;
        if ( bReady == false )
            return ServiceStoreResult::Conflict; // 색인 없는 옛 귓속말 채널이 남아 있을 수 있다. 백필이 끝난 뒤 다음 회차가 다시 부른다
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
                if ( VectorUtil::addUnique( listSenderIndexKey, senderIndexKey ) )
                    transaction.erase( ChatLogic::getSenderIndexTable(), senderIndexKey );
            }
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
            if ( committed != ServiceStoreResult::Ok )
                return committed;
        }
        // 귓속말 채널은 참여자 색인으로 찾아 상대가 보낸 기록까지 채널째 지운다. 기록의 TTL 색인 줄은 대상이 비어 TTL 쓸기가 지운다.
        // 참여자 줄은 채널을 지운 뒤 상대 쪽 짝 줄과 함께 지운다. 중간에 멈추면 남은 줄로 다음 호출이 같은 채널을 다시 지운다
        const string    participantPrefix = ChatWhisperParticipantKey::makePrefix( accountID );
        constexpr int32 kParticipantPage  = ServiceTransaction::kMaxWriteCount / 2; ///< 줄 하나에 지우기 둘(내 줄 · 상대 짝 줄)
        while ( true )
        {
            vector<ServiceRecord>    listParticipant;
            const ServiceStoreResult listed =
                ServiceRecordReader::readPage( connection, ChatLogic::getWhisperParticipantTable(), participantPrefix, "", kParticipantPage, SortOrder::Ascending, listParticipant )._result;
            if ( listed != ServiceStoreResult::Ok )
                return listed;
            if ( listParticipant.empty() )
                break;
            ServiceTransaction transaction;
            vector<AccountID>  listErasedCounterpart; // 같은 상대의 다른 날짜 줄이 쪽 안에 있어도 채널은 한 번만 지운다
            for ( const ServiceRecord& record : listParticipant )
            {
                transaction.erase( ChatLogic::getWhisperParticipantTable(), record._key, record._version );
                AccountID        participantID = kInvalidAccountID;
                UnixMilliseconds dayEnd{};
                AccountID        counterpartID = kInvalidAccountID;
                if ( ChatWhisperParticipantKey::tryParse( record._key, participantID, dayEnd, counterpartID ) == false || counterpartID == accountID )
                    continue; // 깨진 색인 줄이다. 지우기만 한다
                transaction.erase( ChatLogic::getWhisperParticipantTable(), ChatWhisperParticipantKey{ counterpartID, dayEnd, accountID }.view() );
                if ( VectorUtil::contains( listErasedCounterpart, counterpartID ) )
                    continue;
                const optional<string> whisperPrefix = ChatHistoryKey::tryMakePrefix( ChatChannelID::makeWhisper( accountID, counterpartID ) );
                if ( whisperPrefix.has_value() == false )
                    return ServiceStoreResult::Invalid; // 귓속말 채널 id 는 '/' 없는 `whisper.<16진>.<16진>` 이다
                const ServiceStoreResult erased = ServiceCommitRunner::erasePrefix( connection, ChatLogic::getHistoryTable(), *whisperPrefix );
                if ( erased != ServiceStoreResult::Ok )
                    return erased;
                listErasedCounterpart.push_back( counterpartID );
            }
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
            if ( committed != ServiceStoreResult::Ok )
                return committed;
        }
        // 신고 멱등 기록은 키에 신고자 계정이 든다. 신고 레코드(GM 증거)는 두고 기록만 지운다
        return ServiceIdempotency::deleteAccount( connection, accountID );
    }

    void ChatLogic::applyHistoryWrite( bool bCommitted, int32 messageCount, int32 rejectedCount, const vector<string>& listIndexKey, ServiceStoreCompletion completion )
    {
        --_historyWriteCount;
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
        ChatChannelType type                   = ChatChannelType::World;
        const bool      bInvalidHistoryRequest = ChatChannelID::tryParse( channelID, type ) == false || maxCount < 1 || maxCount > ChatLimit::kMaxHistoryPage ||
                                                 cursor.size() > static_cast<size_t>( ChatProtocol::kMaxCursorSize );
        if ( bInvalidHistoryRequest )
        {
            completeSimple( ChatProtocol::Table::getIDOf<ChatHistoryMethod>(), requestTag, ChatServiceResult::fail( OnlineError::kInvalidRequest ) );
            return;
        }
        if ( canReadChannel( accountID, channelID, type ) == false )
        {
            completeSimple( ChatProtocol::Table::getIDOf<ChatHistoryMethod>(), requestTag, ChatResult::NotMember );
            return;
        }
        _store.submit( [channel = string( channelID ), from = string( cursor ), maxCount]( IServiceStoreConnection& connection )
        { return ChatStoreJobs::readHistory( connection, channel, from, maxCount ); },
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
                const AccountBlockState state = IAccountBlockList::getReceiveState( _dependencies._pBlockList, readerID, message._senderID );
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
        completion._method      = ChatProtocol::Table::getIDOf<ChatHistoryMethod>();
        completion._requestTag  = requestTag;
        completion._result      = result;
        completion._listHistory = std::move( listMessage );
        completion._nextCursor  = std::move( nextCursor );
        _completionBuffer.push( std::move( completion ) );
    }

    bool ChatLogic::canReadChannel( AccountID accountID, string_view channelID, ChatChannelType type ) const
    {
        if ( type == ChatChannelType::Whisper )
            return isWhisperParticipant( accountID, channelID );
        const auto memberIt = _mapAccountToMember.find( accountID );
        if ( memberIt == _mapAccountToMember.end() )
            return false;
        const vector<string>& listChannel = memberIt->second._listChannel;
        return VectorUtil::contains( listChannel, channelID );
    }

    void ChatLogic::reportMessage( AccountID accountID, const ChatReportRequest& request, UnixMilliseconds now, uint64 requestTag )
    {
        ChatChannelType type           = ChatChannelType::World;
        const bool      bInvalidReport = ChatChannelID::tryParse( request._channelID, type ) == false || request._sent.count() < 0 ||
                                         ServiceReportStore::isValidCode( request._reason, ChatLimit::kMaxReasonSize ) == false;
        if ( bInvalidReport )
        {
            completeSimple( ChatProtocol::Table::getIDOf<ChatReportMethod>(), requestTag, ChatServiceResult::fail( OnlineError::kInvalidRequest ) );
            return;
        }
        if ( canReadChannel( accountID, request._channelID, type ) == false )
        {
            completeSimple( ChatProtocol::Table::getIDOf<ChatReportMethod>(), requestTag, ChatResult::NotMember );
            return;
        }
        _rateWindow.record( ChatReportWindowKey{ accountID }.view(), _settings.getReportLimit(), [this, accountID, request, now, requestTag]( const SharedWindowDecision& windowReply )
        {
            if ( windowReply.isAllowed() == false )
            {
                completeRejected( ChatProtocol::Table::getIDOf<ChatReportMethod>(), requestTag, windowReply );
                return;
            }
            submitReport( accountID, request, now, requestTag );
        } );
    }

    void ChatLogic::submitReport( AccountID accountID, const ChatReportRequest& request, UnixMilliseconds now, uint64 requestTag )
    {
        ++_reportSequence;
        const uint64 uniqueID = ( _dependencies._serverID << 32 ) | _reportSequence;
        _store.submit( [request, accountID, uniqueID, now, contextCount = _settings._reportContextCount]( IServiceStoreConnection& connection )
        { return ChatStoreJobs::writeReport( connection, request, accountID, uniqueID, now, contextCount ); },
                       [this, requestTag]( ChatServiceResult result )
        { completeSimple( ChatProtocol::Table::getIDOf<ChatReportMethod>(), requestTag, result ); } );
    }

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

    const ServiceIndexTable& ChatLogic::getWhisperParticipantTable()
    {
        static const ServiceIndexTable s_table{ "chat_whisper_participant" };
        return s_table;
    }

    const ServiceIndexTable& ChatLogic::getWhisperParticipantIndexTable()
    {
        static const ServiceIndexTable s_table{ "chat_whisper_participant_expiry" };
        return s_table;
    }
} // namespace sw
