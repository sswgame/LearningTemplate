/**
 * @file OnlinePushRelay.h
 * @brief 다른 서버에 접속한 계정에게 가는 클라이언트 알림의 중계 봉투와, 받는 서버가 그 봉투를 자기 빌드의 알림으로 바꾸는 등록 테이블입니다.
 * @details - 알림 번호(프로토콜 표의 줄 순서)와 알림 본문(B)은 빌드마다 다를 수 있으므로 봉투는 그것을 싣지 않습니다. 알림 이름표 정규 이름, 본문 타입 정규 이름,
 *            본문의 A(본문 타입의 `kBusVersion` 머리)를 싣고, 받는 서버가 자기 빌드의 번호와 B 로 다시 씁니다. 그래서 클라이언트는 언제나 접속한 서버 빌드의 B 를 받습니다.
 *          - 중계할 수 있는 알림은 프로토콜 표의 `OnlineRelayedPushDesc` 줄입니다. 키트 서버 `.cpp` 는 이름 공간 범위의 `OnlinePushRelayEntry` 하나에 표를 넘기고, 알림마다의 항목은 표에서 나옵니다.
 *            표에 없는 알림, 본문 타입이 다른 알림, 본문을 읽지 못한 알림은 받는 쪽의 기록(`OnlinePushRelayLog`)이 세고 알림마다 한 번 오류 로그를 남긴 뒤 버립니다.
 *          - 이름표를 바꾸면 섞인 동안 옛 빌드가 보낸 중계를 찾지 못합니다(위험 10).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Online/Bus/MixedBuildCodec.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <utility>

namespace sw
{
    class MetricCounter;
    class MetricRegistry;
    struct OnlinePushRelay;

    /**
     * @class OnlinePushRelayLog
     * @brief 중계를 바꾸지 못해 버린 일의 로그와 지표 `online_push_relay_rejected_total` 입니다. 중계를 받는 쪽(계정 키트의 접속 상태)이 서버 조립의 레지스트리로 하나 만듭니다.
     * @details 지표는 레지스트리에 올린 카운터로 센다. "한 번만" 로그 상태(`LogOnce`)는 로그 백엔드의 것이라 지표로 쓰지 않는다(`ServerBusReadLog` 와 같은 모양).
     */
    class SW_ONLINE_CORE_SERVER_API OnlinePushRelayLog
    {
    public:
        /** @brief @p registry 에 카운터를 올립니다. 레지스트리는 이 객체보다 오래 살아야 합니다. */
        explicit OnlinePushRelayLog( MetricRegistry& registry );

        OnlinePushRelayLog( const OnlinePushRelayLog& )            = delete;
        OnlinePushRelayLog& operator=( const OnlinePushRelayLog& ) = delete;

        /** @brief 버린 중계 @p relay 를 셉니다. 로그는 (알림, 이유)마다 한 번입니다. */
        void recordRejected( const OnlinePushRelay& relay, const utf8* pReason ) const;

    private:
        MetricCounter* _pRejected; ///< 레지스트리가 소유한다. 생성자가 null 이면 멈춘다. 테스트는 레지스트리에서 같은 카운터를 읽는다
    };

    /** @brief push 중계 봉투입니다(주제 `push.<서버 id>`). */
    REFLECT()
    struct SW_ONLINE_CORE_SERVER_API OnlinePushRelay
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion      = 0;   ///< 의미 버전
        static constexpr int32  kMaxTypeNameSize = 128; ///< `_pushName` · `_bodyType` 의 정규 이름 길이

        PROPERTY( MaxCount = kMaxTypeNameSize )
        string _pushName{}; ///< 알림 이름표의 정규 이름(`ReflectTypeName::typeFullyQualifiedName<MailboxNewMailPush>`)
        PROPERTY( MaxCount = kMaxTypeNameSize )
        string _bodyType{}; ///< 본문 타입의 정규 이름
        PROPERTY( MaxCount = IServerBusTransport::kMaxMessageSize, Min = 0, Max = 255 )
        vector<uint8> _bodyBytes{}; ///< 본문의 A(`MixedBuildCodec::encode`, 본문 타입의 `kBusVersion` 머리)
        PROPERTY()
        AccountID _accountID{ kInvalidAccountID };
        PROPERTY()
        AccountID _senderID{ kInvalidAccountID }; ///< 이 알림을 낳은 계정(초대한 사람)이다. 받는 서버가 받는 계정의 차단으로 거른다. 시스템 알림은 `kInvalidAccountID` 이다

        /** @brief 프로토콜 표 @p TTable 의 이름표 @p TKey 알림과 본문 @p body 로 봉투를 만듭니다. 본문을 쓰지 못하면 오류 로그를 남기고 false 입니다. */
        template <typename TTable, typename TKey>
        [[nodiscard]] static bool tryMake( const AccountID accountID, const typename TTable::template PushOf<TKey>::Body& body, OnlinePushRelay& outRelay )
        {
            using TBody = typename TTable::template PushOf<TKey>::Body;
            static_assert( TTable::template PushOf<TKey>::kRelayed, "a push sent to other servers is declared as an OnlineRelayedPushDesc row" );
            static_assert( HasServerBusVersion<TBody>::value, "a relayed push body declares its semantic version as 'static constexpr uint32 kBusVersion'" );
            outRelay._accountID = accountID;
            outRelay._pushName  = ReflectTypeName::typeFullyQualifiedName<TKey>().c_str();
            outRelay._bodyType  = TBody::StaticType()->_fullyQualifiedName.c_str();
            return MixedBuildCodec::encode( TBody::kBusVersion, body, outRelay._bodyBytes );
        }

        /**
         * @brief 이 빌드의 알림 번호와 B 본문으로 바꿉니다(항목은 `OnlinePushRelayEntry`).
         * @return 항목이 없거나, 본문 타입이 다르거나, 본문을 읽지 못하면 @p log 가 세고 (알림, 이유)마다 한 번 오류 로그를 남긴 뒤 false 입니다.
         */
        [[nodiscard]] bool convert( uint16& outType, BitWriter& outBody, const OnlinePushRelayLog& log ) const;
    };

    /**
     * @class OnlinePushRelayEntry
     * @brief 키트 하나가 중계하는 알림들의 등록 항목입니다. 알림은 프로토콜 표의 `OnlineRelayedPushDesc` 줄에서 나옵니다. 제 정적 등록자(`StaticAutoRegister`)로 오르고 내립니다. 키트 서버 `.cpp` 의 이름 공간 범위에 둡니다.
     * @details 키트 이미지의 항목은 모듈 등록이 붙이고 떼므로 핫 리로드는 옛 항목을 뗀 뒤 새 항목을 붙인다(겹친 이름에 멈추는 표라 새 이미지가 먼저 오르면 안 된다).
     */
    class SW_ONLINE_CORE_SERVER_API OnlinePushRelayEntry final
    {
    public:
        /**
         * @brief 등록 표의 형식입니다. 겹친 이름은 멈춘다(`Fatal`).
         * @details 언리얼 · Godot 의 클래스 등록은 오류 뒤 먼저 것을 두지만, 여기서 빠진 항목의 알림은 다른 서버가 조용히 받지 못하고 고칠 곳은 항목 선언이다.
         */
        using EntryList                         = RegistrationList<const OnlinePushRelayEntry, DuplicateNamePolicy::Fatal>;
        static constexpr const utf8* kEntryType = "online push relay";

        /**
         * @param pName 로그와 목록에 쓰는 이름(문자열 리터럴, 빌드 안에서 하나뿐)입니다.
         * 두 번째 인자는 키트의 프로토콜 표(`MailboxProtocol::Table{}`)입니다. 번호와 본문 타입이 표의 줄 하나에서 나와 짝이 어긋날 수 없습니다.
         */
        template <typename TTable>
        OnlinePushRelayEntry( const utf8* pName, TTable, source_location site = source_location::current() )
            : OnlinePushRelayEntry( pName, TTable::kRangeBase, makeListRow<TTable>(), site )
        {
            static_assert( TTable::kHasRelayedPush, "the protocol table has no OnlineRelayedPushDesc row to relay" );
        }

        OnlinePushRelayEntry( const OnlinePushRelayEntry& )            = delete;
        OnlinePushRelayEntry& operator=( const OnlinePushRelayEntry& ) = delete;

        const utf8* getEntryName() const { return _pName; }
        int32       getEntryOrder() const { return static_cast<int32>( _rangeBase ); }
        /** @brief 등록 표입니다(`NamedEntryRegistry<OnlinePushRelayEntry>` 가 올리고 내린다). 함수 정적이라 정적 초기화 순서와 상관없이 처음 쓸 때 선다. */
        static EntryList& getEntries();

        /** @brief 영역이 @p rangeBase 인 키트의 항목이 없으면 프로세스를 멈춥니다. 중계 줄이 있는 키트 서비스가 설 때 부릅니다(없으면 받는 서버가 그 키트의 중계를 모두 버린다). */
        static void requireRange( uint16 rangeBase );

    private:
        friend struct OnlinePushRelay;

        using FullyQualifiedNameFunction = hashed_string ( * )();
        using ConvertFunction            = bool ( * )( const vector<uint8>& bodyBytes, BitWriter& outBody );

        /** @brief 중계하는 알림 하나입니다. */
        struct Row
        {
            FullyQualifiedNameFunction _pGetPushFullyQualifiedName{ nullptr };
            FullyQualifiedNameFunction _pGetBodyFullyQualifiedName{ nullptr };
            ConvertFunction            _pConvert{ nullptr };
            uint16                     _type{ 0 };
        };

        /** @brief 표의 중계 줄마다 `Row` 하나를 만듭니다. */
        template <typename TTable>
        struct RowCollector
        {
            vector<Row> _listRow{};

            template <typename TKey>
            void visit()
            {
                using Push = typename TTable::template PushOf<TKey>;
                if constexpr ( Push::kRelayed )
                {
                    static_assert( HasServerBusVersion<typename Push::Body>::value, "a relayed push body declares its semantic version as 'static constexpr uint32 kBusVersion'" );
                    _listRow.push_back( Row{ &ReflectTypeName::typeFullyQualifiedName<TKey>, &getBodyFullyQualifiedName<typename Push::Body>, &convertBody<typename TTable::MessageTypes, typename Push::Body>,
                                             TTable::template getPushTypeOf<TKey>() } );
                }
            }
        };

        OnlinePushRelayEntry( const utf8* pName, uint16 rangeBase, vector<Row> listRow, source_location site );

        template <typename TTable>
        static vector<Row> makeListRow()
        {
            RowCollector<TTable> collector;
            TTable::forEachPush( collector );
            return std::move( collector._listRow );
        }

        /** @brief @p relay 의 알림(이름표 정규 이름)입니다. 올라온 항목에 없으면 nullptr 입니다. */
        static const Row* findRow( const OnlinePushRelay& relay );

        template <typename TBody>
        static hashed_string getBodyFullyQualifiedName()
        {
            return TBody::StaticType()->_fullyQualifiedName;
        }

        /** @brief 본문 A 를 혼합 빌드 읽기로 읽어 이 빌드의 B 로 씁니다. */
        template <typename TMessageTypes, typename TBody>
        [[nodiscard]] static bool convertBody( const vector<uint8>& bodyBytes, BitWriter& outBody )
        {
            TBody body{};
            if ( MixedBuildCodec::decode( bodyBytes.data(), bodyBytes.size(), TBody::kBusVersion, body )._result != ServerBusReadResult::Read )
                return false;
            return TMessageTypes::write( outBody, body );
        }

        /** @brief 항목을 올리고 그 등록을 소유하는 구독을 돌려줍니다. 이름이 없으면 모든 구성에서 멈춥니다(겹친 이름은 목록 정책이 멈춘다). */
        [[nodiscard]] static Subscription subscribeOrStop( const OnlinePushRelayEntry* pEntry );

    private:
        const utf8*                                     _pName;
        vector<Row>                                     _listRow;
        uint16                                          _rangeBase;
        StaticAutoRegister<const OnlinePushRelayEntry*> _autoRegister; ///< 칸을 다 채운 뒤 만들어 먼저 사라진다
    };
} // namespace sw
