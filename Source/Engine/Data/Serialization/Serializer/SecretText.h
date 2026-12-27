/**
 * @file SecretText.h
 * @brief 글로 나가지 않는 비밀 값 형식입니다(`Secret32` 는 해시 · 토큰 · 키 32 바이트, `SecretText` 는 비밀번호, `SecretBytes` 는 외부 로그인 티켓).
 * @details 비밀을 `uint8[32]` · `string` 칸으로 두면 JSON · XML 덤프, 인스펙터, 로그 서식이 그 값을 그대로 적는다 — 쓰는 곳마다 가리는 것을 기억해야 한다.
 *          이 형식은 로그 서식 · 글 변환이 없어 `%#` 에 넘기면 컴파일되지 않고, 글 직렬화는 값 대신 `kSecretRedactedText` 를 쓰며 그 글을 다시 읽는 것은 실패다
 *          (가린 글이 값으로 돌아오지 않는다). 값은 `reveal` 로만 꺼낸다 — 검색 한 번으로 비밀을 만지는 곳이 모두 나온다. 사라질 때 바이트를 지운다.
 *          JSON 의 `SecretText` 칸만 문서의 글을 중간 사본 없이 값으로 읽는다(`JSONValue::readSecret`, 설정 파일의 개발 계정 비밀번호 · 키 파일).
 *          Rust `secrecy::SecretBox`(Debug 는 가리고 꺼내기는 `expose_secret`) · Kubernetes `Secret` 값 형식과 같은 규칙이다. 언리얼 · 유니티 · Godot 엔진엔 이 자리가 없다.
 *
 *          바이너리(`BinarySerializer` · `LayoutSerializer`)는 값을 싣는다 — 저장 레코드와 암호화된 연결의 메시지가 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct PropertyInfo;

    class SerializeContext;

    /** @brief 비밀 형식의 글 직렬화가 값 대신 쓰는 글입니다. 이 글을 다시 읽으면 실패한다. */
    inline constexpr const utf8* kSecretRedactedText = "[redacted]";

    /** @brief 반사 칸이 비밀 형식을 품었는지 가립니다. 글 읽기의 거절(`JSONFields`)과 못 읽은 칸 원문 가리기(`SchemaOrphanValue::makeUnreadableText`)가 이 판정 하나를 쓴다. */
    struct SW_API SecretTypeUtil
    {
        /** @brief @p typeName 이 비밀 형식(`SecretText` · `SecretBytes` · `Secret32`)이면 true 입니다. */
        [[nodiscard]] static bool isSecretType( const hashed_string& typeName );
        /** @brief @p prop 의 값 · 원소 · 키 어느 깊이에든, 구조체 칸 안까지 들어가 비밀 형식이 있으면 true 입니다. */
        [[nodiscard]] static bool hasSecret( const PropertyInfo& prop, const SerializeContext& context );
    };

    /** @brief 32 바이트 비밀입니다(비밀번호 해시 · 토큰 비밀과 그 다이제스트 · 장치 비밀 · 세션 키). */
    REFLECT()
    class SW_API Secret32
    {
    public:
        REFLECT_BODY();
        static constexpr const utf8* kTypeName = "Secret32"; ///< 리플렉션 형식 이름. 타입 표가 서기 전에도 비밀 칸을 가르므로 `StaticType()` 으로 찾지 않는다
        static constexpr int32       kSize     = 32;
        using Bytes                            = uint8[kSize];

        /** @brief 글 처리기(쓰기는 `kSecretRedactedText`, 읽기는 실패)를 직렬화 문맥에 등록합니다. 기본 문맥이 만들어질 때 한 번 부른다. */
        static void registerSerializeHandler( SerializeContext& context );

        Secret32() = default;
        ~Secret32();

        Secret32( const Secret32& )            = default;
        Secret32& operator=( const Secret32& ) = default;

        /** @brief 값을 꺼냅니다(암호 연산 · 전송에 넘길 때만). */
        Bytes&       reveal() { return _byteArray; }
        const Bytes& reveal() const { return _byteArray; }
        /** @brief 걸리는 시간이 값에 매이지 않는 비교입니다. */
        [[nodiscard]] bool isEqual( const Secret32& other ) const;
        void               secureZero();

    private:
        PROPERTY( Min = 0, Max = 255 )
        uint8 _byteArray[kSize]{};
    };

    /** @brief 글 비밀(비밀번호)입니다. 넣기는 자유이고 꺼내기는 `reveal` 뿐입니다. 길이 상한은 받는 쪽 규칙이 정하고, 스키마 결합형은 `kMaxWireSize` 까지만 싣습니다. */
    REFLECT()
    class SW_API SecretText
    {
    public:
        REFLECT_BODY();
        static constexpr const utf8* kTypeName    = "SecretText"; ///< 리플렉션 형식 이름(`Secret32::kTypeName` 과 같은 까닭)
        static constexpr int32       kMaxWireSize = 128;

        /** @brief 글 처리기(쓰기는 `kSecretRedactedText`, 읽기는 실패)를 직렬화 문맥에 등록합니다. 기본 문맥이 만들어질 때 한 번 부른다. */
        static void registerSerializeHandler( SerializeContext& context );

        SecretText() = default;
        // NOLINTBEGIN(misc-explicit-constructor): 넣기는 자유다 — 글이 비밀 형식으로 바뀌는 쪽은 드러나는 것이 없다. 꺼내기만 `reveal` 로 이름을 댄다
        SecretText( string_view text );
        SecretText( const string& text );
        SecretText( const utf8* pText );
        // NOLINTEND(misc-explicit-constructor)
        ~SecretText();

        // 옮기기는 두지 않는다 — 짧은 글은 옮겨도 원본의 작은 글 버퍼에 남는다. 복사하고 원본이 사라질 때 지운다
        SecretText( const SecretText& ) = default;
        SecretText& operator=( const SecretText& other );

        /**
         * @brief @p environmentName 환경 변수가 있으면(빈 값 `FOO=` 도) @p outSecret 에 담고 true 입니다. 이름이 비거나 변수가 없으면 비운 채 false 이고 로그는 남기지 않습니다.
         * @details 환경 변수를 비밀 형식으로 옮기는 곳은 여기 하나다(서버 비밀 `ServerSecret::read` 도 이 길을 탄다). 받은 그릇은 옮긴 뒤 지운다.
         */
        [[nodiscard]] static bool tryReadEnvironment( string_view environmentName, SecretText& outSecret );
        /**
         * @brief `tryReadEnvironment` 에 더해 빈 값도 없음으로 봅니다.
         * @details 켜고 끄는 키 · 토큰(서버 운영 토큰 · 클라이언트 텔레메트리 키)처럼 없음이 정해진 뜻인 변수가 쓴다. 클라이언트도 읽으므로 서버 전용 `ServerSecret` 이 아니라 여기 둔다.
         */
        [[nodiscard]] static bool tryReadEnvironmentNonEmpty( string_view environmentName, SecretText& outSecret )
        {
            return tryReadEnvironment( environmentName, outSecret ) && outSecret.empty() == false;
        }

        /** @brief 값을 꺼냅니다(해시 · 전송에 넘길 때만). */
        string_view reveal() const { return _text; }
        bool        empty() const { return _text.empty(); }
        size_t      size() const { return _text.size(); }
        void        secureZero();
        /** @brief @p other 와 같은지 봅니다. 앞부분이 맞는 길이가 시간으로 드러나지 않게 비교한다(OAuth state 대조). */
        [[nodiscard]] bool isEqual( string_view other ) const;

    private:
        PROPERTY( MaxCount = SecretText::kMaxWireSize )
        string _text{};
    };

    /**
     * @brief 바이트 비밀(외부 로그인 티켓 — ID · 액세스 토큰, 저장소 레코드 · 캐시 값 바이트)입니다. 프로토콜 구조체의 칸으로 바이너리에 실리고 글에는 가린 글만 나갑니다.
     * @details `SecretText` 의 상한(128)에 들지 않는 토큰을 담는다. 상한은 `kMaxWireSize` 이고 받는 쪽 규칙(로그인의 티켓 상한)이 더 좁힐 수 있다. 사라지거나 덮일 때 지운다.
     *          칸이 아닌 그릇(저장소 레코드 `ServiceRecord` · 캐시 값 `CacheValue`)으로 쓰면 상한은 그 계약이 정한다. 그 그릇들은 복사되므로 복사가 막힌 `SecretBuffer` 대신 이것을 든다.
     */
    REFLECT()
    class SW_API SecretBytes
    {
    public:
        REFLECT_BODY();
        static constexpr const utf8* kTypeName    = "SecretBytes"; ///< 리플렉션 형식 이름(`Secret32::kTypeName` 과 같은 까닭)
        static constexpr int32       kMaxWireSize = 8192;

        /** @brief 글 처리기(쓰기는 `kSecretRedactedText`, 읽기는 실패)를 직렬화 문맥에 등록합니다. 기본 문맥이 만들어질 때 한 번 부른다. */
        static void registerSerializeHandler( SerializeContext& context );

        SecretBytes() = default;
        SecretBytes( const void* pData, size_t size );
        ~SecretBytes();

        SecretBytes( const SecretBytes& ) = default;
        // 옮기기는 블록째 넘겨 원본에 바이트가 남지 않는다. `SecretText` 가 옮기기를 두지 않은 까닭은 짧은 글 버퍼인데 vector 에는 그것이 없다
        SecretBytes( SecretBytes&& other ) noexcept;
        SecretBytes& operator=( const SecretBytes& other );
        SecretBytes& operator=( SecretBytes&& other ) noexcept;

        /** @brief 값을 꺼냅니다(제공자 확인 · 저장소 드라이버 · 레코드 코덱에 넘길 때만). */
        const vector<uint8>& reveal() const { return _bytes; }
        /** @brief 블록째 꺼내고 이 그릇은 비웁니다(사본 없음). 꺼낸 바이트는 지우지 않으니 이미 봉인된 봉투처럼 비밀이 아닌 값만 받는다. */
        [[nodiscard]] vector<uint8> release() { return std::exchange( _bytes, vector<uint8>{} ); }
        /** @brief @p other 와 같은 바이트인지 봅니다. 앞부분이 맞는 길이가 시간으로 드러나지 않게 비교한다(캐시 비교 후 쓰기의 기대 값). */
        [[nodiscard]] bool isEqual( const SecretBytes& other ) const;
        /** @brief 값을 글로 봅니다(토큰 글을 읽는 제공자). 사본을 만들지 않는다. */
        string_view revealText() const { return string_view( reinterpret_cast<const utf8*>( _bytes.data() ), _bytes.size() ); }
        bool        empty() const { return _bytes.empty(); }
        size_t      size() const { return _bytes.size(); }
        void        secureZero();

    private:
        PROPERTY( MaxCount = SecretBytes::kMaxWireSize, Min = 0, Max = 255 )
        vector<uint8> _bytes{};
    };
} // namespace sw
