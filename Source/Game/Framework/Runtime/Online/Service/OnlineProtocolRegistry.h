/**
 * @file OnlineProtocolRegistry.h
 * @brief 온라인 키트 프로토콜의 메시지 타입 목록, 등록 항목, 레지스트리입니다. 접속 핸드셰이크의 첫 필드인 온라인 스키마 해시가 여기서 나옵니다.
 * @details - 키트의 메시지 타입 목록(`XxxProtocol::MessageTypes`, `OnlineMessageTypes<...>`)은 프로토콜 표가 메서드 · 알림 줄에서 끌어내고, 키트는 그 목록으로만 메시지를 쓰고 읽습니다.
 *            목록에 없는 타입을 이 길로 쓰거나 읽으면 컴파일이 멈춥니다. 이 길을 지나지 않는 본문은 셋입니다. 빈 본문(본문 없는 요청과 알림),
 *            `kRateLimited` 응답의 자세한 본문(varuint 기다릴 시간, `OnlineError`), 서버 버스 본문(자기 기술형 A, 주제 정의 `ServerBusTopic`. 배포 중 빌드가 섞이므로 B 가 아니다)입니다.
 *            버스에만 쓰는 타입은 이 목록에 넣지 않습니다. 넣으면 서버끼리만 쓰는 필드를 바꿀 때 클라이언트가 업데이트를 받습니다.
 *          - 키트는 Shared `.cpp` 의 이름 공간 범위 객체로 `OnlineProtocolEntry` 하나를 두고 프로토콜 표(`XxxProtocol::Table`, `OnlineProtocolTable`)를 넘깁니다.
 *            모듈을 올리면 레지스트리에 등록되고 내리면 제거됩니다. 그래서 메시지를 쓰는 목록과 해시에 섞는 목록이 같은 선언 하나이고,
 *            키트가 해시용 목록을 따로 적는 곳은 없습니다.
 *          - 키트 서비스(클라이언트 `OnlineClientService` · 서버 `IOnlineServerService`)는 `getProtocol` 로 이 항목을 돌려줘야 합니다.
 *            그래서 항목 없이는 서비스를 만들 수 없고, 서비스를 가진 키트는 빠짐없이 해시에 섞입니다.
 *          - 해시는 이 빌드에 올라온 항목 전부의 영역, 프로토콜 표의 이름 순서, 메시지 타입마다의 스키마 해시(`LayoutSerializer::getSchemaHash`)를 섞습니다.
 *            필드, 순서, 범위 키, 열거자가 바뀌면 손 버전 없이 해시가 바뀝니다. 클라이언트가 키트 일부만 올려도 서버와 같은 값이 나와야 하므로 빌드 전체를 섞습니다.
 *            서버와 클라이언트는 같은 빌드로 배포하므로 같은 키트 모듈이 오르고 같은 해시가 나옵니다.
 *            한쪽만 키트 모듈을 끄거나(프로젝트 매니페스트 `_listModuleOverride`) 핫 리로드로 바꾸면 그쪽 해시만 달라져 접속이 `kVersionMismatch` 로 거절됩니다. 의도한 동작입니다.
 *          - 메서드와 알림 번호는 프로토콜 표의 줄 순서이고, 그 이름 순서가 해시에 섞입니다. 같은 타입을 받는 두 메서드(`TradeIDRequest` 를 받는 Lock 과 Cancel)의
 *            번호를 맞바꾸면 이름 순서가 바뀌어 해시가 달라지므로, 빌드가 다른 서버와 클라이언트는 접속 때 갈립니다.
 *          - 프로토콜 표의 해시는 메서드마다 (요청, 응답, 호출 규칙)을 차례로 섞으므로 한 메서드가 받는 타입을 목록 안의 다른 타입으로 바꾼 빌드도 접속에서 갈립니다.
 *            메시지마다 머리에 싣는 타입 스키마 해시(`LayoutSerializer::write`)는 같은 짝을 메시지 단위로 한 번 더 확인합니다(어긋나면 읽기가 `SchemaMismatch`).
 *          - 메시지 타입에 코덱이 없으면(적격이 아니면) 해시를 계산하는 기동 때 이유와 함께 프로세스가 멈춥니다(`LayoutSerializer::getSchemaHash`).
 *          언리얼 `FNetworkVersion::GetLocalNetworkVersion`(빌드에서 나온 값 하나를 접속 때 비교)에 해당합니다(기억에 의존).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include <tuple>
#include <type_traits>

namespace sw
{
    /**
     * @brief 키트 하나가 와이어에 싣는 메시지 타입 목록입니다. 메시지를 쓰고 읽는 길은 이것뿐이며, 목록을 낸 프로토콜 표의 해시가 등록 항목에 섞입니다.
     * @details 메시지는 스키마 결합형(B, `LayoutSerializer`)입니다. 타입은 `REFLECT` 와 `PROPERTY` 만 가지며, 범위와 길이는 `Min`, `Max`, `MaxCount` 로 적습니다.
     *          범위 밖 값은 잘라 쓰지 않고 쓰기가 실패합니다. 중첩 타입(목록의 원소, 필드 구조체)은 바깥 타입의 해시에 섞이므로 목록에 적지 않습니다.
     * @tparam TMessage 요청, 응답, 알림 본문의 최상위 타입들(클라이언트와 주고받는 것만 넣는다. 서버 버스 본문은 `ServerBusTopic`)
     */
    template <typename... TMessage>
    struct OnlineMessageTypes
    {
        template <typename T>
        static constexpr bool kContains = ( std::is_same_v<T, TMessage> || ... );

        /** @brief @p message 를 @p outWriter 에 씁니다. 범위 밖 값이 있으면 false 이고 이유를 로그에 남깁니다. 고칠 곳은 값을 만든 코드입니다. */
        template <typename T>
        [[nodiscard]] static bool write( [[maybe_unused]] BitWriter& outWriter, [[maybe_unused]] const T& message )
        {
            static_assert( kContains<T>, "the type is not in this kit's OnlineMessageTypes - add it there so its schema hash joins the online schema hash" );
            if constexpr ( std::is_same_v<T, OnlineNoBody> )
            {
                return true;
            }
            else
            {
                if ( LayoutSerializer::write( message, outWriter ) )
                    return true;
                SW_LOG_ERROR_ID( "OnlineProtocol.MessageOutOfRange", "Online message '%#' has a value outside its declared range and was not written", ReflectTypeName::typeFullyQualifiedName<T>().c_str() );
                return false;
            }
        }

        /** @brief @p reader 에 남은 비트 전체를 메시지 하나로 읽습니다. `Ok` 일 때만 @p inoutMessage 를 바꿉니다. 받은 바이트라 로그는 부르는 쪽이 정합니다. */
        template <typename T>
        [[nodiscard]] static LayoutReadResult read( [[maybe_unused]] BitReader& reader, [[maybe_unused]] T& inoutMessage )
        {
            static_assert( kContains<T>, "the type is not in this kit's OnlineMessageTypes - add it there so its schema hash joins the online schema hash" );
            if constexpr ( std::is_same_v<T, OnlineNoBody> )
                return LayoutReadResult::Ok;
            else
                return LayoutSerializer::read( reader, inoutMessage );
        }
    };

    template <typename TProtocol, uint16 RangeBase, typename TMethodList, typename TPushList, typename TErrorBodyList = OnlineErrorBodyList<>>
    struct OnlineProtocolTable;

    /**
     * @brief 키트 프로토콜의 표입니다. 메서드와 타입의 짝, 호출 규칙, 알림 본문을 줄마다 적습니다. 번호 · 이름 · 메시지 목록 · 해시 · 서버 디스패치 · 클라이언트 `call` 이 모두 여기서 나옵니다.
     * @details 메서드를 더할 때 고치는 곳은 표의 줄 하나다(새 동작인 서버 `handleCall` 은 빠지면 컴파일되지 않는다). 메서드 번호는 @p RangeBase + 1 부터, 알림 종류는 @p RangeBase + 0x80 부터 줄 순서로 연속이라 새 줄은 끝에 더합니다.
     *          중간에 넣거나 두 줄을 맞바꾸면 이름 순서 해시가 바뀌어 빌드가 다른 서버와 클라이언트가 접속 때 갈립니다.
     *          메서드는 이름표로 부릅니다: `call<MailboxClaimMethod>( … )` · `OnlineServerCall<MailboxClaimMethod>` · `getIDOf<MailboxClaimMethod>()` · `MethodOf<MailboxClaimMethod>::Request`.
     *          값으로 오버로드를 고르는 자리(`onCallSucceeded` · `onPush`)는 `NetMessageKey<이름표>` 를 받습니다.
     * @tparam TProtocol 표를 둔 구조체 `<키트>Protocol`. 이름표 `<키트><이름>Method` 에서 `<이름>` 을 자르는 데만 쓰므로 아직 완성되지 않은 형식이어도 된다
     * @code
     *     struct SW_KIT_API MailboxProtocol
     *     {
     *         static constexpr uint16 kMethodRange = 0x0500;
     *         using Table = OnlineProtocolTable<MailboxProtocol, kMethodRange,
     *                                           OnlineMethodList<OnlineMethodDesc<struct MailboxClaimMethod, MailboxMailRequest, MailboxClaimReply, OnlineMethodFlag::RequiresIdempotencyKey>>,
     *                                           OnlinePushList<OnlinePushDesc<struct MailboxNewMailPush, MailboxNewMail>>>;
     *     };
     * @endcode
     */
    template <typename TProtocol, uint16 RangeBase, typename... TMethod, typename... TPush, typename... TErrorBody>
    struct OnlineProtocolTable<TProtocol, RangeBase, OnlineMethodList<TMethod...>, OnlinePushList<TPush...>, OnlineErrorBodyList<TErrorBody...>>
    {
    private: // `MethodOf` · `PushOf` 별칭은 클래스가 완성되기 전에 읽으므로 먼저 선언한다
        /** @brief 이름표가 @p TKey 인 줄의 자리입니다. 없거나 둘이면 컴파일되지 않습니다. */
        template <typename TKey, typename... TRow>
        static constexpr int32 findRow()
        {
            static_assert( ( 0 + ... + ( std::is_same_v<TKey, typename TRow::Key> ? 1 : 0 ) ) == 1, "the key is not in this protocol table, or two rows share it" );
            int32 index = 0;
            (void)( ( std::is_same_v<TKey, typename TRow::Key> || ( ++index, false ) ) || ... );
            return index;
        }

    public:
        using MessageTypes = OnlineMessageTypes<typename TMethod::Request..., typename TMethod::Reply..., typename TPush::Body..., TErrorBody...>;
        /** @brief 메서드마다 이름표로 만든 @p TPerMethod 하나를 담는 튜플입니다(클라이언트의 메서드별 대기 표). */
        template <template <typename> class TPerMethod>
        using MethodTuple = std::tuple<TPerMethod<typename TMethod::Key>...>;

        static constexpr uint16 kRangeBase = RangeBase;
        static constexpr int32  kCount     = static_cast<int32>( sizeof...( TMethod ) );
        static constexpr int32  kPushCount = static_cast<int32>( sizeof...( TPush ) );

        static constexpr bool kHasRelayedPush = ( TPush::kRelayed || ... ); ///< 다른 서버로 중계하는 알림 줄(`OnlineRelayedPushDesc`)이 있다

        static_assert( kCount < OnlineMethodRange::kMethodCount, "the methods must fit in the method half of the range" );
        static_assert( kPushCount <= OnlineMethodRange::kSize - OnlineMethodRange::kMethodCount, "the pushes must fit in the push half of the range" );

        /** @brief 이름표 @p TKey 메서드의 0부터 시작하는 번호입니다(줄 순서). 지표와 테이블의 인덱스로 씁니다. */
        template <typename TKey>
        static constexpr int32 getIndexOf()
        {
            return findRow<TKey, TMethod...>();
        }
        /** @brief 이름표 @p TKey 메서드의 와이어 번호입니다. */
        template <typename TKey>
        static constexpr uint16 getIDOf()
        {
            return toMethodID( getIndexOf<TKey>() );
        }
        /** @brief 이름표 @p TKey 알림의 와이어 종류입니다. */
        template <typename TKey>
        static constexpr uint16 getPushTypeOf()
        {
            return static_cast<uint16>( RangeBase + OnlineMethodRange::kMethodCount + findRow<TKey, TPush...>() );
        }

        /** @brief 이름표 @p TKey 메서드의 줄(`OnlineMethodDesc`)입니다. */
        template <typename TKey>
        using MethodOf = std::tuple_element_t<static_cast<size_t>( findRow<TKey, TMethod...>() ), std::tuple<TMethod...>>;
        /** @brief 이름표 @p TKey 알림의 줄(`OnlinePushDesc` · `OnlineRelayedPushDesc`)입니다. */
        template <typename TKey>
        using PushOf = std::tuple_element_t<static_cast<size_t>( findRow<TKey, TPush...>() ), std::tuple<TPush...>>;

        /** @brief 줄 번호 @p index 의 와이어 번호입니다. */
        static constexpr uint16 toMethodID( int32 index ) { return static_cast<uint16>( RangeBase + 1 + index ); }
        /** @brief `toMethodID` 의 역입니다. 이 표의 메서드가 아니면 -1 입니다. */
        static constexpr int32 toIndex( uint16 methodID )
        {
            const int32 index = static_cast<int32>( methodID ) - ( static_cast<int32>( RangeBase ) + 1 );
            return 0 <= index && index < kCount ? index : constant::InvalidIndex::kInt32;
        }

        /** @brief 번호가 @p methodID 인 메서드의 이름(`MailboxClaimMethod` 의 `Claim`)입니다. 표에 없으면 비어 있습니다. */
        static string_view findMethodName( uint16 methodID )
        {
            string_view name{};
            (void)( ( methodID == getIDOf<typename TMethod::Key>() ? ( name = getKeyName<typename TMethod::Key, true>(), true ) : false ) || ... );
            return name;
        }
        /** @brief `findMethodName` 의 역입니다. 이름이 @p name 인 메서드의 와이어 번호이고, 표에 없으면 비어 있습니다. */
        [[nodiscard]] static optional<uint16> findMethodID( [[maybe_unused]] string_view name )
        {
            optional<uint16> methodID{};
            (void)( ( name == getKeyName<typename TMethod::Key, true>() ? ( methodID = getIDOf<typename TMethod::Key>(), true ) : false ) || ... );
            return methodID;
        }
        /** @brief 메서드 이름을 줄 순서대로 모읍니다(지표 라벨 · 스키마 해시). */
        static vector<string> makeListMethodName() { return vector<string>{ string( getKeyName<typename TMethod::Key, true>() )... }; }
        /** @brief 알림 이름을 줄 순서대로 모읍니다(스키마 해시). */
        static vector<string> makeListPushName() { return vector<string>{ string( getKeyName<typename TPush::Key, false>() )... }; }

        /** @brief 번호가 @p methodID 인 메서드의 `visitor.visit<이름표>()` 를 부릅니다. 표에 없으면 false 입니다. */
        template <typename TVisitor>
        static bool visitMethod( uint16 methodID, [[maybe_unused]] TVisitor& visitor )
        {
            return ( ( methodID == getIDOf<typename TMethod::Key>() ? ( visitor.template visit<typename TMethod::Key>(), true ) : false ) || ... );
        }

        /** @brief 번호가 @p type 인 알림의 `visitor.visit<이름표>()` 를 부릅니다. 표에 없으면 false 입니다. */
        template <typename TVisitor>
        static bool visitPush( uint16 type, [[maybe_unused]] TVisitor& visitor )
        {
            return ( ( type == getPushTypeOf<typename TPush::Key>() ? ( visitor.template visit<typename TPush::Key>(), true ) : false ) || ... );
        }

        /** @brief 알림 줄마다 `visitor.visit<이름표>()` 를 줄 순서대로 부릅니다. */
        template <typename TVisitor>
        static void forEachPush( [[maybe_unused]] TVisitor& visitor )
        {
            ( visitor.template visit<typename TPush::Key>(), ... );
        }

        /** @brief 번호가 @p methodID 인 줄에 적은 키트 규칙(`OnlineMethodDesc` 의 `TRule::kValue`)입니다. 규칙 없는 줄이거나 표에 없는 번호면 @p fallback 입니다. */
        template <typename TValue>
        static constexpr TValue getRuleOf( uint16 methodID, TValue fallback )
        {
            (void)( ( methodID == getIDOf<typename TMethod::Key>() ? ( fallback = getRowRule<typename TMethod::Rule>( fallback ), true ) : false ) || ... );
            return fallback;
        }

        /** @brief 로그인 없이 부를 수 있는 메서드인지입니다. */
        static constexpr bool isAnonymous( uint16 methodID ) { return ( ( methodID == getIDOf<typename TMethod::Key>() && TMethod::kAnonymous ) || ... ); }
        /** @brief 멱등 키가 필수인(상태를 바꾸는) 메서드인지입니다. 줄의 호출 규칙(`RequiresIdempotencyKey`)을 읽는다. */
        static constexpr bool needsIdempotencyKey( uint16 methodID ) { return ( ( methodID == getIDOf<typename TMethod::Key>() && TMethod::kRequiresIdempotencyKey ) || ... ); }

        /** @brief 메서드마다 (요청, 응답, 호출 규칙), 알림마다 본문을 차례로 섞습니다. 그래서 한 메서드의 타입만 목록 안의 다른 타입으로 바꾼 빌드도 값이 다릅니다. */
        [[nodiscard]] static uint64 computeMessageHash()
        {
            Hasher hasher;
            ( hasher.add( computeBodyHash<typename TMethod::Request>() ).add( computeBodyHash<typename TMethod::Reply>() ).add( TMethod::kFlagBits ), ... );
            ( hasher.add( computeBodyHash<typename TPush::Body>() ), ... );
            ( hasher.add( computeBodyHash<TErrorBody>() ), ... );
            return hasher.finish();
        }

    private:
        template <typename TBody>
        [[nodiscard]] static uint64 computeBodyHash()
        {
            if constexpr ( std::is_same_v<TBody, OnlineNoBody> )
                return 0;
            else
                return LayoutSerializer::getSchemaHash<TBody>();
        }

        template <typename TRule, typename TValue>
        static constexpr TValue getRowRule( [[maybe_unused]] TValue fallback )
        {
            if constexpr ( std::is_same_v<TRule, OnlineNoMethodRule> )
                return fallback;
            else
                return TRule::kValue;
        }

        /** @brief 이름표에서 키트 이름과 뒷말(`Method` · `Push`)을 뺀 이름입니다. 이름표가 `<키트><이름><뒷말>` 꼴이 아니면 컴파일되지 않습니다. */
        template <typename TKey, bool kIsMethod>
        static string_view getKeyName()
        {
            static constexpr ReflectTypeName kKeyName      = ReflectTypeName::make<TKey>();
            static constexpr ReflectTypeName kProtocolName = ReflectTypeName::make<TProtocol>();
            static constexpr string_view     kName         = cutKeyName( string_view( kKeyName.c_str(), kKeyName.size() ), string_view( kProtocolName.c_str(), kProtocolName.size() ), kIsMethod ? string_view( "Method" ) : string_view( "Push" ) );
            static_assert( kName.empty() == false, "an online key is named <Kit><Name>Method or <Kit><Name>Push, and its table lives in <Kit>Protocol" );
            return kName;
        }
        static constexpr string_view cutKeyName( string_view keyName, string_view protocolName, string_view suffix )
        {
            constexpr string_view kProtocolSuffix = "Protocol";
            if ( protocolName.size() <= kProtocolSuffix.size() || protocolName.substr( protocolName.size() - kProtocolSuffix.size() ) != kProtocolSuffix )
                return {};
            const string_view prefix = protocolName.substr( 0, protocolName.size() - kProtocolSuffix.size() ); // 이름공간까지 같아야 한다
            if ( keyName.size() <= prefix.size() + suffix.size() )
                return {};
            if ( keyName.substr( 0, prefix.size() ) != prefix || keyName.substr( keyName.size() - suffix.size() ) != suffix )
                return {};
            return keyName.substr( prefix.size(), keyName.size() - prefix.size() - suffix.size() );
        }
    };

    /**
     * @class OnlineProtocolEntry
     * @brief 키트 프로토콜 하나의 등록 항목입니다. 제 정적 등록자(`StaticAutoRegister`)로 오르고 내립니다. 키트는 Shared `.cpp` 의 이름 공간 범위에 둡니다.
     * @details 모듈을 올릴 때 등록되고 내릴 때 제거돼야 빌드의 키트 목록과 같아집니다. 함수 안의 정적 객체로 두면 처음 부를 때에야 등록돼 클라이언트와 서버가 어긋납니다.
     *          키트 이미지의 항목은 모듈 등록이 붙이고 떼므로 핫 리로드는 옛 항목을 뗀 뒤 새 항목을 붙인다(겹친 이름에 멈추는 표라 새 이미지가 먼저 오르면 안 된다).
     *          메시지 스키마 해시는 타입 등록이 끝난 뒤(`OnlineProtocolRegistry::computeSchemaHash`)에 계산합니다. 정적 초기화 순서는 타입 등록보다 앞설 수 있기 때문입니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API OnlineProtocolEntry final
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 등록 표의 형식입니다. 겹친 이름은 멈춘다: 빠진 항목은 스키마 해시에서 빠져 이 빌드가 다른 서버와 어긋난다. */
        using EntryList = RegistrationList<const OnlineProtocolEntry, DuplicateNamePolicy::Fatal>;

        static constexpr const utf8* kEntryType = "Online protocol";

        /**
         * @param pName 로그에 쓰는 이름(문자열 리터럴). 빌드 안에서 하나뿐이어야 하며, 없거나 겹치면 해시가 키트 목록과 어긋나므로 모든 구성에서 프로세스를 멈춥니다.
         * 두 번째 인자는 키트의 프로토콜 표(`XxxProtocol::Table{}`)입니다. 영역, 이름 순서, 메서드와 타입의 짝을 여기서 가져옵니다.
         */
        template <typename TTable>
        OnlineProtocolEntry( const utf8* pName, TTable, source_location site = source_location::current() )
            : OnlineProtocolEntry( pName, TTable::kRangeBase, &computeMethodHash<TTable>, &TTable::computeMessageHash, &TTable::findMethodID, site )
        {
        }

        OnlineProtocolEntry( const OnlineProtocolEntry& )            = delete;
        OnlineProtocolEntry& operator=( const OnlineProtocolEntry& ) = delete;

        uint16 getMethodRange() const { return _methodRange; }

        const utf8* getEntryName() const { return _pName; }
        /** @brief 영역 순(같으면 이름 순)으로 늘어놓아 해시가 모듈 로드 순서와 상관없게 한다. */
        int32 getEntryOrder() const { return static_cast<int32>( _methodRange ); }
        /** @brief 등록 표입니다(`NamedEntryRegistry<OnlineProtocolEntry>` 가 올리고 내린다). 함수 정적이라 정적 초기화 순서와 상관없이 처음 쓸 때 선다. */
        static EntryList& getEntries();

    private:
        friend struct OnlineProtocolRegistry;

        using SchemaHashFunction   = uint64 ( * )();
        using FindMethodIDFunction = optional<uint16> ( * )( string_view );

        OnlineProtocolEntry( const utf8* pName, uint16 methodRange, SchemaHashFunction pComputeMethodHash, SchemaHashFunction pComputeMessageHash, FindMethodIDFunction pFindMethodID, source_location site );

        /** @brief 항목을 올리고 그 등록을 소유하는 구독을 돌려줍니다. 이름이 없으면 모든 구성에서 멈춥니다(겹친 이름은 목록 정책이 멈춘다). */
        [[nodiscard]] static Subscription subscribeOrStop( const OnlineProtocolEntry* pEntry );

        /** @brief 표의 메서드와 알림 이름을 줄 순서대로 섞은 해시입니다(`computeNameOrderHash`). */
        template <typename TTable>
        [[nodiscard]] static uint64 computeMethodHash()
        {
            return computeNameOrderHash( TTable::makeListMethodName(), TTable::makeListPushName() );
        }

        /** @brief 메서드 이름 목록과 알림 이름 목록을 순서대로 섞습니다. 순서가 와이어 번호이므로 두 이름의 위치를 맞바꾸면 값이 바뀝니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static uint64 computeNameOrderHash( const vector<string>& listMethodName, const vector<string>& listPushName );

    private:
        const utf8*                                    _pName;
        SchemaHashFunction                             _pComputeMethodHash;
        SchemaHashFunction                             _pComputeMessageHash;
        FindMethodIDFunction                           _pFindMethodID;
        uint16                                         _methodRange;
        StaticAutoRegister<const OnlineProtocolEntry*> _autoRegister; ///< 칸을 다 채운 뒤 만들어 먼저 사라진다
    };

    /**
     * @struct OnlineProtocolRegistry
     * @brief 키트 프로토콜 항목의 레지스트리입니다. GameFramework 에 하나 있고 키트 모듈이 로드될 때 항목이 오릅니다.
     */
    struct SW_GAME_API OnlineProtocolRegistry
    {
        /**
         * @brief 올라온 항목 전부의 영역, 프로토콜 표의 이름 순서, 메시지 스키마 해시와 `OnlineProtocolConstant::kBaseVersion`, Hello 답의 몸(`OnlineLimitSettings`)을 섞은 온라인 스키마 해시입니다.
         * @details 영역 순(같으면 이름 순)으로 섞으므로 모듈을 로드한 순서와 상관없이 같은 값입니다. 호스트와 클라이언트가 `initialize` 때 한 번 부릅니다.
         */
        [[nodiscard]] static uint64 computeSchemaHash();
        /**
         * @brief `<항목 이름>.<메서드 이름>`(`Leaderboard.GetScoresOf`)의 와이어 번호입니다. 설정이 메서드를 이름으로 가리킬 때 씁니다. 그런 항목이나 메서드가 없으면 비어 있습니다.
         * @details 항목 이름에 점이 들 수 있어 마지막 점에서 자른다.
         */
        [[nodiscard]] static optional<uint16> findMethodID( string_view qualifiedName );
    };
} // namespace sw
