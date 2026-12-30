/**
 * @file SerializeReadParams.h
 * @brief 리플렉션 읽기 · 쓰기(`BinarySerializer` · `JSONSerializer` · `XMLSerializer`)의 옵션과 읽기 결과입니다. 세 형식이 같은 것을 받습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct SchemaOrphanValue;

    /**
     * @enum ReadStrictness
     * @brief 리플렉션 읽기가 기록과 타입의 어긋남을 어떻게 다룰지입니다. 형식마다 이름을 나누지 않고 읽기 입구의 인자로 고릅니다.
     * @details 언리얼은 같은 태그 직렬화 안에서 `FPropertyTag` 를 못 맞추면 건너뛰는 한 길이고, 유니티 `JsonUtility.FromJsonOverwrite` 도 모르는 칸을 버리는 한 길이다.
     *          여기는 저작 파일 · 혼합 빌드 메시지(엄격)와 영속 레코드 · 설정 층(소프트)이 함께 있어 둘을 인자로 가른다.
     */
    ENUM()
    enum class ReadStrictness : uint8
    {
        Strict, ///< 모르는 · 읽지 못한 칸은 실패다. 컨텍스트의 건너뛰기 깃발(`setSkipUnknownProperties` · `setSkipUnreadableProperties`)이 넘기라는 것만 넘긴다
        Soft,   ///< 기록 타입이 다르면 바꿔 읽고(`SchemaReadUtil::tryCoerceBinaryPayload`), 모르는 · 읽지 못한 칸은 orphan 으로 모은다
    };

    /**
     * @brief 리플렉션 쓰기(`BinarySerializer` · `JSONSerializer` · `XMLSerializer` 의 `serialize`)의 모드입니다. 기본값은 머리 없는 본문입니다.
     * @details 세 형식이 이 옵션 하나를 쓴다. 언리얼 `FArchive` 의 깃발, 유니티 `JsonUtility.ToJson( obj, prettyPrint )` 처럼 모드를 이름 대신 인자로 받는다.
     *          버전 머리는 바이너리에서 본문 앞 uint32, JSON 에서 첫 키 `_schemaVersion`, XML 에서 루트 속성 `_schemaVersion` 이다.
     *          모르는 칸 다시 싣기는 바이너리만, 들여쓰기는 JSON 만, 기본값 빼기는 XML 만 본다(형식마다 정말 다른 칸). 텍스트 쓰기에 모르는 칸을 주면 쓰지 않고 오류다.
     */
    class SW_API SerializeWriteParams
    {
    public:
        constexpr SerializeWriteParams()
            : _bVersionHeader{ 0 }, _bOmitDefaults{ 0 } {}

        /** @brief 본문 앞에 버전 머리 @p version 을 붙입니다(`SerializeReadParams::versioned` 가 읽는 배치). */
        [[nodiscard]] static constexpr SerializeWriteParams versioned( const uint32 version )
        {
            SerializeWriteParams params;
            params._version        = version;
            params._bVersionHeader = 1;
            return params;
        }

        /**
         * @brief 읽을 때 담아 둔 이 빌드가 모르는 칸(@p listUnknown, 소프트 읽기의 orphan 중 이름이 빈 것)을 받은 바이트 그대로 본문 뒤에 싣습니다. 바이너리만 받습니다.
         * @details 영속 레코드를 옛 빌드가 고쳐 다시 써도 새 빌드가 더한 칸의 값이 남는다(언리얼 `FPropertyTag` 보관, protobuf unknown fields 와 같은 자리).
         *          아는 이름의 칸 · 읽지 못한 아는 칸(이름이 있다) · 다른 와이어 버전의 값은 싣지 않고 오류 로그와 false 입니다. @p listUnknown 은 쓰기가 끝날 때까지 살아 있어야 합니다.
         */
        [[nodiscard]] SerializeWriteParams withUnknown( const vector<SchemaOrphanValue>& listUnknown ) const
        {
            SerializeWriteParams params = *this;
            params._pListUnknown        = &listUnknown;
            return params;
        }
        /** @brief 임시 목록은 받지 않습니다. 옵션이 주소만 들어, 옵션을 담아 둔 뒤 쓰면 사라진 목록을 읽습니다. */
        SerializeWriteParams withUnknown( vector<SchemaOrphanValue>&& ) const = delete;

        /** @brief JSON 을 @p indentSpaces 칸 들여 씁니다. 0 이면 한 줄입니다(기본값). XML 은 문서 쓰기가 정한 들여쓰기 하나이고 바이너리는 들여쓰기가 없습니다. */
        [[nodiscard]] constexpr SerializeWriteParams withIndent( const uint8 indentSpaces ) const
        {
            SerializeWriteParams params = *this;
            params._indentSpaces        = indentSpaces;
            return params;
        }

        /**
         * @brief 형식 기본값(기본 생성한 객체)과 같은 칸을 쓰지 않습니다. 에셋 파일에 적는 글의 모양이고 XML 만 받습니다(언리얼 CDO 델타 직렬화).
         * @details 필수 칸 · 목록 원소의 열쇠 칸은 늘 쓴다(`PropertySerializer::isAlwaysWritten`). 빠진 칸은 새로 만든 객체에 읽을 때만 기본값이다 — 살아 있는 객체에 다시 읽을 글에는 쓰지 않는다.
         *          JSON 은 다른 프로그램(수집 서버 · 스크립트 · 웹 응답)도 읽는 글이고 그쪽은 C++ 의 기본값을 모르므로 빼지 않는다.
         */
        [[nodiscard]] constexpr SerializeWriteParams withoutDefaults() const
        {
            SerializeWriteParams params = *this;
            params._bOmitDefaults       = 1;
            return params;
        }

        [[nodiscard]] constexpr bool                             shouldOmitDefaults() const { return _bOmitDefaults != 0; }
        [[nodiscard]] constexpr bool                             hasVersionHeader() const { return _bVersionHeader != 0; }
        [[nodiscard]] constexpr uint32                           getVersion() const { return _version; }
        [[nodiscard]] constexpr const vector<SchemaOrphanValue>* getUnknown() const { return _pListUnknown; }
        [[nodiscard]] constexpr uint8                            getIndentSpaces() const { return _indentSpaces; }

    private:
        const vector<SchemaOrphanValue>* _pListUnknown{ nullptr };
        uint32                           _version{ 0 };
        uint8                            _indentSpaces{ 0 };
        uint8                            _bVersionHeader : 1;
        uint8                            _bOmitDefaults  : 1;
    };

    /**
     * @brief 리플렉션 읽기(`BinarySerializer` · `JSONSerializer` · `XMLSerializer` 의 `deserialize`)의 모드입니다. 기본값은 머리 없는 본문을 엄격하게 읽기입니다.
     * @details 만드는 함수로만 조합을 고른다. 소프트 읽기의 orphan 은 부르는 쪽이 받거나(`soft`) 버전 읽기가 정책으로 판정한다(`versioned`). 받을 곳 없이 버리는 조합은 없다.
     *          텍스트(JSON · XML) 엄격 읽기는 모르는 칸 · 읽지 못한 값 · 범위 밖 값 · 빠진 필수 칸(`PROPERTY( Required )`)을 모두 오류 로그로 알린다(`StrictReadResult::report`).
     *          로그의 출처는 타입 이름이고, 파일 · 설정 이름을 적으려면 `reportAs` 로 준다. 바이너리 엄격 읽기는 필수 칸을 보지 않는다(쿠커나 같은 빌드가 쓴 것).
     */
    class SW_API SerializeReadParams
    {
    public:
        /** @brief 머리 없는 본문을 엄격하게 읽습니다. 실패해도 이미 쓴 프로퍼티는 되돌리지 않으므로 임시 객체에 읽습니다. */
        constexpr SerializeReadParams()
            : _bVersionHeader{ 0 } {}

        /**
         * @brief 머리 없는 본문을 소프트로 읽고 orphan 을 @p outListOrphan 에 모읍니다. orphan 의 판단은 부르는 쪽이 합니다.
         * @details 읽지 못한 필드는 orphan 으로 넘어가고 읽기 전 값으로 남는다(`ObjectReadSession`). 바이너리는 payload 크기만큼 건너뛰고,
         *          기록 타입이 같은데 payload 를 끝까지 읽지 못한 필드는 이관하지 않고 orphan 이다(엄격 읽기와 같은 판정).
         */
        [[nodiscard]] static SerializeReadParams soft( vector<SchemaOrphanValue>& outListOrphan )
        {
            SerializeReadParams params;
            params._strictness     = ReadStrictness::Soft;
            params._pOutListOrphan = &outListOrphan;
            return params;
        }
        /** @brief 임시 목록은 받지 않습니다. 읽은 orphan 을 부르는 쪽이 볼 수 없습니다. */
        static SerializeReadParams soft( vector<SchemaOrphanValue>&& ) = delete;

        /**
         * @brief 버전 머리가 @p expectedVersion 과 정확히 같을 때만 본문을 읽습니다(이관하지 않는다). 다르면 `VersionMismatch` 입니다.
         * @details 바이너리 `Strict` 는 혼합 빌드 메시지 · 캐시가 쓴다. 모르는 이름 · 읽지 못한 필드는 컨텍스트의 두 깃발이 정하고 중첩 구조체까지 같은 정책이다.
         *          바이너리 `Soft` 는 영속 상태가 쓴다. orphan 이 하나라도 있으면 거절하고(`SchemaOrphanPolicy::Reject`), 컨텍스트가 두 깃발을 모두 켰을 때만 버린다.
         *          텍스트 `Soft` 는 orphan 을 경고하고 버린다(`SchemaOrphanPolicy::Ignore`, 사람이 고치는 저작 파일). 텍스트 `Strict` 는 orphan 이 있으면 거절한다.
         *          다른 판은 `Schema.VersionMismatch` 로그가 판을 적는다.
         */
        [[nodiscard]] static constexpr SerializeReadParams versioned( const uint32 expectedVersion, const ReadStrictness strictness )
        {
            SerializeReadParams params;
            params._strictness      = strictness;
            params._expectedVersion = expectedVersion;
            params._bVersionHeader  = 1;
            return params;
        }

        /** @brief 텍스트 엄격 읽기가 문제를 알릴 때 출처로 @p sourceName(파일 · 설정 이름)을 적습니다. 기본은 타입 이름입니다. @p sourceName 은 읽기가 끝날 때까지 살아 있어야 합니다. */
        [[nodiscard]] constexpr SerializeReadParams reportAs( const string_view sourceName ) const
        {
            SerializeReadParams params = *this;
            params._sourceName         = sourceName;
            return params;
        }
        /** @brief 끝이 0 인 이름을 받습니다(아래 임시 막기와 겹쳐 모호해지지 않게 따로 둔다). */
        [[nodiscard]] constexpr SerializeReadParams reportAs( const utf8* pSourceName ) const { return reportAs( string_view{ pSourceName } ); }
        /** @brief 임시 문자열은 받지 않습니다. 옵션이 글자 주소만 들어, 옵션을 담아 둔 뒤 읽으면 사라진 글을 봅니다(`soft` · `withUnknown` 과 같다). */
        SerializeReadParams reportAs( string&& ) const = delete;

        [[nodiscard]] constexpr ReadStrictness             getStrictness() const { return _strictness; }
        [[nodiscard]] constexpr bool                       hasVersionHeader() const { return _bVersionHeader != 0; }
        [[nodiscard]] constexpr uint32                     getExpectedVersion() const { return _expectedVersion; }
        [[nodiscard]] constexpr vector<SchemaOrphanValue>* getOrphanOutput() const { return _pOutListOrphan; }
        [[nodiscard]] constexpr string_view                getSourceName() const { return _sourceName; }

    private:
        vector<SchemaOrphanValue>* _pOutListOrphan{ nullptr };
        string_view                _sourceName;
        uint32                     _expectedVersion{ 0 };
        ReadStrictness             _strictness{ ReadStrictness::Strict };
        uint8                      _bVersionHeader : 1;
    };

    /**
     * @enum SerializeReadResult
     * @brief 리플렉션 읽기(`deserialize`)의 결과입니다. 실패를 셋으로 가릅니다.
     * @details "본문을 못 읽음" 과 "읽었지만 범위 밖 값" 을 가른다. 둘이 같으면 호출부가 실패에서 바로 돌아가며 이미 모은 orphan(모르는 키 · 읽지 못한 값)을
     *          알리지 않고, 범위 밖 값을 "JSON 이 아니다" 로 알린다. 부르는 쪽의 한 모양: `NotParsed` 만 바로 돌아간다(모은 것이 없다).
     *          `Rejected` 는 orphan 을 모두 알린 뒤 실패로 돌려준다.
     */
    ENUM()
    enum class [[nodiscard]] SerializeReadResult : uint8
    {
        Read,            ///< 읽었습니다. 소프트 읽기의 orphan 이 있으면 그 판단은 부르는 쪽이 합니다
        NotParsed,       ///< 본문을 읽지 못했습니다(문서 구문 · 루트 이름 · 스트림 머리 · 태그 · 크기). orphan 은 모이지 않았습니다
        Rejected,        ///< 본문은 읽었으나 값이 계약을 어겼습니다(범위 밖 · 금지된 필드 · 엄격 읽기의 orphan · 빠진 필수 칸). orphan 은 끝까지 모였습니다
        VersionMismatch, ///< 버전 머리가 기대한 값과 다릅니다
    };

    /** @brief `deserialize` 가 읽은 결과와 버전 머리입니다. */
    struct [[nodiscard]] SerializeRead
    {
        SerializeReadResult _result{ SerializeReadResult::NotParsed };
        uint32              _readVersion{ 0 }; ///< 버전 읽기가 읽은 판(텍스트는 `_schemaVersion`)입니다. 버전 읽기가 아니거나 머리가 잘렸으면 0 입니다

        [[nodiscard]] constexpr bool isRead() const { return _result == SerializeReadResult::Read; }
    };
} // namespace sw
