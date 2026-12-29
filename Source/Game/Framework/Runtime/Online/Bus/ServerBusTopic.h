/**
 * @file ServerBusTopic.h
 * @brief 서버 버스 주제 정의입니다. 주제 하나가 이름과 본문 타입을 함께 가지고, 그 타입으로만 쓰고 읽습니다.
 * @details - `ServerBusTopic<T>` 는 고정 이름 주제, `ServerBusTopicFamily<T>` 는 접미사가 붙는 주제(`chat.channel.<채널>`)입니다. `static constexpr` 객체로 선언합니다.
 *          - 본문은 `T::kBusVersion`(타입 안의 `static constexpr uint32`, 의미 버전) 머리 + A 입니다(`MixedBuildCodec`). 없으면 컴파일이 멈춥니다.
 *            필드 이름 짝짓기로 감당할 수 없는 변경(뜻이 바뀜, 기본값을 처리할 수 없는 새 필드)에서만 버전을 올립니다. 다르면 섞인 동안 거절합니다(이관 없음).
 *          - 읽기는 받은 버스 앞(`ServerBus`)을 함께 받는다. 실패는 그 앞의 읽기 기록(`ServerBusReadLog`)이 매번 세고 (타입, 결과, 받은 버전)마다 한 번 오류 로그를 남긴다. 부르는 쪽은 결과만 보고 버립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Bus/MixedBuildCodec.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <type_traits>

namespace sw
{
    /** @brief 주제 정의의 `read` 결과입니다. */
    ENUM()
    enum class [[nodiscard]] ServerBusReadResult : uint8
    {
        Read            ENUMERATOR( Text = "read" ),                                                                                       ///< 읽었습니다
        OtherTopic      ENUMERATOR( Text = "other topic" ),                                                                                ///< 이 주제의 메시지가 아닙니다(로그 없음)
        VersionMismatch ENUMERATOR( Text = "semantic version differs" ),                                                                   ///< 의미 버전이 다릅니다(섞인 빌드)
        Unreadable      ENUMERATOR( Text = "a known field could not be read (unknown enumerator, changed type) or the bytes are broken" ), ///< 아는 필드를 읽지 못했거나(모르는 열거자, 바뀐 타입) 바이트가 깨졌습니다
        OutOfRange      ENUMERATOR( Text = "a value is outside its declared range" ),                                                      ///< 선언된 범위(`Min`, `Max`, `MaxCount`) 밖입니다
    };

    class MetricCounter;
    class MetricRegistry;

    /**
     * @class ServerBusReadLog
     * @brief 버스 읽기 거절의 로그와 지표 `server_bus_rejected_total` 입니다. 서버 조립이 하나 들고 버스 앞(`ServerBus`)들이 나눠 받습니다.
     * @details 지표는 조립의 레지스트리에 올린 카운터로 센다(언리얼 서버 · Prometheus 클라이언트처럼 주인이 등록한 카운터). "한 번만" 로그 상태(`LogOnce`)는 로그 백엔드의 것이라 지표로 쓰지 않는다.
     */
    class SW_GAME_API ServerBusReadLog
    {
    public:
        /** @brief @p registry 에 카운터를 올립니다. 레지스트리는 이 객체보다 오래 살아야 합니다. */
        explicit ServerBusReadLog( MetricRegistry& registry );

        ServerBusReadLog( const ServerBusReadLog& )            = delete;
        ServerBusReadLog& operator=( const ServerBusReadLog& ) = delete;

        /** @brief 거절을 셉니다. 로그는 (타입, 결과, 받은 버전)마다 한 번입니다. 배포 중 채팅 중계에서 메시지마다 로그를 쓰지 않으려는 것입니다. */
        void recordRejected( const hashed_string& typeFullyQualifiedName, string_view topic, ServerBusReadResult result, uint32 readVersion ) const;

        /** @brief 크기 상한을 넘어 발행하지 않은 메시지를 알립니다(매번). 고칠 곳은 값을 만든 코드라 지표로 세지 않습니다. */
        static void recordTooLarge( const hashed_string& typeFullyQualifiedName, string_view topic, int32 byteCount );
        /** @brief 주제 규칙(`IServerBusTransport::isValidTopic`) 밖이라 발행하지 않은 메시지를 알립니다(매번). 고칠 곳은 접미사를 만든 코드입니다. */
        static void recordInvalidTopic( const hashed_string& typeFullyQualifiedName, string_view topic );

    private:
        MetricCounter* _pRejected; ///< 레지스트리가 소유한다. 생성자가 null 이면 멈춘다. 테스트는 레지스트리에서 같은 카운터를 읽는다
    };

    /** @brief @p T 에 `static constexpr uint32 kBusVersion` 이 있는가입니다. */
    template <typename T, typename = void>
    struct HasServerBusVersion : std::false_type
    {
    };

    template <typename T>
    struct HasServerBusVersion<T, std::void_t<decltype( T::kBusVersion )>> : std::is_same<std::remove_cv_t<decltype( T::kBusVersion )>, uint32>
    {
    };

    /** @class ServerBusTopic @brief 고정 이름 주제입니다. */
    template <typename T>
    class ServerBusTopic
    {
        static_assert( HasServerBusVersion<T>::value, "a server bus body type declares its semantic version as 'static constexpr uint32 kBusVersion'" );

    public:
        explicit constexpr ServerBusTopic( const utf8* pName )
            : _pName{ pName }
        {
        }

        const utf8* getName() const { return _pName; }
        bool        matches( const ServerBusMessage& message ) const { return message._topic == _pName; }

        /** @brief @p message 를 발행합니다. 쓰지 못했거나 크기 상한을 넘거나 주제가 규칙 밖이면 오류 로그를 남기고 false 입니다(고칠 곳은 값을 만든 코드입니다). */
        [[nodiscard]] bool publish( ServerBus& bus, const T& message ) const { return publishTo( bus, _pName, message ); }

        /** @brief 이 주제의 메시지이면 @p outMessage 로 읽습니다. `Read` 일 때만 @p outMessage 를 바꿉니다. 거절은 @p bus 의 읽기 기록이 셉니다. */
        ServerBusReadResult read( const ServerBus& bus, const ServerBusMessage& message, T& outMessage ) const
        {
            if ( matches( message ) == false )
                return ServerBusReadResult::OtherTopic;
            return ServerBusTopic<T>::decode( bus, message, outMessage );
        }

        /**
         * @brief 다른 서버가 이 주제로 낸 메시지를 @p outMessage 로 읽었으면 true 입니다. 주제가 다르거나 이 서버(@p bus)가 낸 것이면 읽지 않고 false 입니다.
         * @details 이 서버가 낸 것은 낸 자리에서 이미 처리했다. 읽기 거절은 `read` 처럼 @p bus 의 읽기 기록이 센다(받는 쪽은 주기 다시 읽기를 기다린다).
         */
        [[nodiscard]] bool readFromPeer( const ServerBus& bus, const ServerBusMessage& message, T& outMessage ) const
        {
            if ( matches( message ) == false || message.getOriginServerID() == bus.getServerID() )
                return false;
            return ServerBusTopic<T>::decode( bus, message, outMessage ) == ServerBusReadResult::Read;
        }

    private:
        template <typename U>
        friend class ServerBusTopicFamily;

        /** @brief @p topic 으로 쓰고 보냅니다. 두 주제 정의가 함께 씁니다. 전송은 규칙 밖 주제를 경고만 남기고 버리므로 그 전에 거절해 false 로 알린다. */
        [[nodiscard]] static bool publishTo( ServerBus& bus, string_view topic, const T& message )
        {
            if ( IServerBusTransport::isValidTopic( topic ) == false )
            {
                ServerBusReadLog::recordInvalidTopic( T::StaticType()->_fullyQualifiedName, topic );
                return false;
            }
            vector<uint8> bytes;
            if ( MixedBuildCodec::encode( T::kBusVersion, message, bytes ) == false )
                return false;
            if ( static_cast<int32>( bytes.size() ) > IServerBusTransport::kMaxMessageSize )
            {
                ServerBusReadLog::recordTooLarge( T::StaticType()->_fullyQualifiedName, topic, static_cast<int32>( bytes.size() ) );
                return false;
            }
            bus.publishBytes( topic, bytes );
            return true;
        }

        /** @brief 주제를 이미 확인한 메시지를 읽고, 실패를 알립니다. 두 주제 정의가 함께 씁니다. */
        static ServerBusReadResult decode( const ServerBus& bus, const ServerBusMessage& message, T& outMessage )
        {
            const MixedBuildRead read = MixedBuildCodec::decode( message._bytes.data(), message._bytes.size(), T::kBusVersion, outMessage );
            if ( read._result == MixedBuildReadResult::Read )
                return ServerBusReadResult::Read;
            const ServerBusReadResult busResult = toBusResult( read._result );
            bus._readLog.recordRejected( T::StaticType()->_fullyQualifiedName, message._topic, busResult, read._readVersion );
            return busResult;
        }

        static ServerBusReadResult toBusResult( const MixedBuildReadResult result )
        {
            static constexpr auto kResults = EnumArray<MixedBuildReadResult, ServerBusReadResult>::makeKeyed( {
                {           MixedBuildReadResult::Read,            ServerBusReadResult::Read},
                {MixedBuildReadResult::VersionMismatch, ServerBusReadResult::VersionMismatch},
                {     MixedBuildReadResult::Unreadable,      ServerBusReadResult::Unreadable},
                {     MixedBuildReadResult::OutOfRange,      ServerBusReadResult::OutOfRange},
            } );
            return kResults[result];
        }

        const utf8* _pName;
    };

    /** @class ServerBusTopicFamily @brief 접두사 뒤에 접미사가 붙는 주제입니다. 접두사는 `.` 으로 끝납니다(`"chat.channel."`). */
    template <typename T>
    class ServerBusTopicFamily
    {
        static_assert( HasServerBusVersion<T>::value, "a server bus body type declares its semantic version as 'static constexpr uint32 kBusVersion'" );

    public:
        explicit constexpr ServerBusTopicFamily( const utf8* pPrefix )
            : _pPrefix{ pPrefix }
        {
        }

        string makeTopic( string_view suffix ) const
        {
            StringBuilder<constant::buffer::kMax128> topic;
            topic.appendFormat( "%#%#", _pPrefix, suffix );
            return topic.toString();
        }

        bool matches( const ServerBusMessage& message ) const { return matchesTopic( message._topic ); }

        /** @brief 이 가족의 메시지이면 접미사, 아니면 빈 글입니다. */
        string_view findSuffix( const ServerBusMessage& message ) const
        {
            if ( matches( message ) == false )
                return {};
            return string_view( message._topic ).substr( string_view( _pPrefix ).size() );
        }

        /** @brief `makeTopic( suffix )` 로 @p message 를 발행합니다. 실패 규칙은 `ServerBusTopic::publish` 와 같습니다. */
        [[nodiscard]] bool publish( ServerBus& bus, string_view suffix, const T& message ) const { return ServerBusTopic<T>::publishTo( bus, makeTopic( suffix ), message ); }

        /** @brief 이 가족의 메시지이면 @p outMessage 로 읽습니다. `Read` 일 때만 @p outMessage 를 바꿉니다. 거절은 @p bus 의 읽기 기록이 셉니다. */
        ServerBusReadResult read( const ServerBus& bus, const ServerBusMessage& message, T& outMessage ) const
        {
            if ( matches( message ) == false )
                return ServerBusReadResult::OtherTopic;
            return ServerBusTopic<T>::decode( bus, message, outMessage );
        }

    private:
        friend struct ServerBusTopicFamilyTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief @p topic 이 이 가족의 주제(접두사 + 빈 아닌 접미사)이면 true 입니다. */
        bool matchesTopic( string_view topic ) const
        {
            const string_view prefix( _pPrefix );
            return topic.size() > prefix.size() && StringUtil::startsWith( topic, prefix );
        }

    private:
        const utf8* _pPrefix;
    };
} // namespace sw
