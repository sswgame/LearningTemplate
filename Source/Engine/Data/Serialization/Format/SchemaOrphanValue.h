/**
 * @file SchemaOrphanValue.h
 * @brief 리플렉션 읽기 · 쓰기 옵션(`SerializeReadParams` · `SerializeWriteParams`), orphan(모르는 필드) 기록과 정책, 스크래치 인스턴스, 값 강제 변환입니다.
 * @details 세 형식(바이너리 · JSON · XML)의 읽기가 함께 쓰는 형식 독립 부분만 둔다. 형식마다 다른 상수(XML 태그 이름)는 그 직렬화기 안에 있다.
 *          판이 다른 데이터의 이관은 여기가 아니라 판 사슬이다: 타입 판 `REFLECT( Version = N )` + `SW_TYPE_VERSION_PATCH`(상태 바이트 `StateIO::reflected` · 서비스 레코드 `ServiceRecordUtil`), XML 에셋 종류마다
 *          `SW_ASSET_FORMAT_UPGRADE`(`FormatUpgradeStep.h`), 바이트 형식은 선언이 단계를 든다(`FormatDesc`), 스키마 결합형은 `SW_LAYOUT_SCHEMA_MIGRATION`. 버전 읽기(`SerializeReadParams::versioned`) 자체는 판이 다르면 거절한다 —
 *          부르는 쪽이 사슬로 올린 뒤 지금 판으로 읽는다.
 */
#pragma once
#include "Core/Delegate/Delegate.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Format/BinaryWireVersion.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Foundation/Reflection/TypedAddress.h"

namespace sw
{
    enum class FieldReadResult : uint8;
    enum class CompressionCodecType : uint8; // 정의는 Foundation/Compression/CompressionCodecType.h — 이 헤더의 포함 상한 때문에 앞선언만 둔다

    struct PropertyInfo;
    struct TypeInfo;

    class SerializeContext;
    class ReflectValueBinding;

    // ------------------------------------------------------------------------------
    // 1) SchemaOrphanValue: 현재 TypeInfo 에 맞는 슬롯이 없거나 적용하지 못한 기록 필드
    // ------------------------------------------------------------------------------
    struct SW_API SchemaOrphanValue
    {
        hashed_string     _name;
        uint32            _nameHash{ 0 };
        uint32            _wireTypeHash{ 0 };                        ///< 바이너리에 적힌 프로퍼티 타입 해시(없으면 0)
        BinaryWireVersion _wireVersion{ kCurrentBinaryWireVersion }; ///< 바이너리 값을 적은 버전이다. 그대로 다시 쓸 때(`SerializeWriteParams::withUnknown`) 같은 버전으로 읽는다
        SecretBytes       _binary;                                   ///< 값 바이트. 영속 레코드의 모르는 칸이면 비밀(비밀번호 해시 · 토큰)일 수 있어 사라질 때 지운다
        string            _text;
        /**
         * @brief 텍스트 형식에 적힌 이름 그대로입니다(타입이 모르는 키, 태그, 속성). 경고에 출력하는 데만 씁니다.
         *        안쪽 원소(컴포넌트, 구조체 필드)의 이름은 그 타입 이름이 앞에 붙습니다(`SpriteComponent.<모르는 이름>`).
         * @details 파일의 모르는 이름은 전역 이름 테이블에 넣지 않으므로 `_name` 이 비고 해시만 남는다. 그대로는 "어느 필드를 버렸나"를
         *          말할 수 없다. 바이너리는 이름을 싣지 않아 항상 비어 있다.
         */
        string _writtenName;

        /**
         * @brief 경고 · 오류에 적을 이름입니다. 텍스트에 적힌 이름(`_writtenName`)이 먼저이고, 없으면 intern 이름(`_name`), 둘 다 없으면(바이너리의 해시뿐인 값) `#<해시>` 입니다.
         * @details 만드는 함수 셋이 모두 `_nameHash` 를 채운다. 경고 · 거절 오류 · 엄격 읽기가 이 한 곳으로 적는다.
         */
        [[nodiscard]] string getDisplayName() const;

        // orphan 을 만드는 곳은 아래 셋뿐이다. 세 형식의 객체 읽기는 `ObjectReadSession::appendOrphan` 으로만 목록에 넣는다(읽기 한 번의 개수 · 바이트 상한).
        /**
         * @brief 텍스트 형식에 적힌 모르는 이름(JSON 키 · XML 태그 · 속성) 하나의 원문 @p text 입니다.
         * @details 파일의 모르는 이름을 전역 이름 표에 넣지 않는다. 아는 이름이면 그것을, 아니면 해시만 든다. @p pOwnerTypeName 이 있으면 경고에 찍을 이름 앞에 붙는다(`SpriteComponent.<모르는 이름>`).
         */
        [[nodiscard]] static SchemaOrphanValue makeUnknownName( string_view writtenName, const utf8* pOwnerTypeName, string text );
        /** @brief 타입에 있는데 읽지 못한 칸 @p prop 의 텍스트 원문입니다(JSON · XML). 칸이 어느 깊이에든 비밀을 품으면(`SecretTypeUtil::hasSecret`) 원문을 지우고 가린 글만 든다. */
        [[nodiscard]] static SchemaOrphanValue makeUnreadableText( const PropertyInfo& prop, const SerializeContext& context, string text );
        /** @brief 바이너리 칸 하나의 값 바이트입니다(모르는 태그 · 읽지 못한 칸). @p nameHash 가 0 이면 @p name 의 해시를 씁니다. */
        [[nodiscard]] static SchemaOrphanValue makeBinary( const hashed_string& name, uint32 nameHash, uint32 wireTypeHash, const uint8* pBytes, uint32 byteCount, BinaryWireVersion wireVersion );
    };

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
     *          모르는 칸 다시 싣기 · 압축은 바이너리만, 들여쓰기는 JSON 만, 기본값 빼기는 XML 만 본다(형식마다 정말 다른 칸). 텍스트 쓰기에 모르는 칸 · 압축을 주면 쓰지 않고 오류다.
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
         * @brief 아카이브 객체 섹션(`Archive::serializeObject`)의 바이너리 본문을 @p codec 으로 압축합니다. 바이너리만 받고, 텍스트 형식에 주면 쓰지 않고 오류다.
         * @details 직렬화기(`BinarySerializer`)는 이 칸을 보지 않는다 — 압축은 본문을 다 쓴 뒤 섹션 단위로 한다(언리얼 `FArchive::SerializeCompressed` 자리).
         */
        [[nodiscard]] constexpr SerializeWriteParams withCompression( const CompressionCodecType codec ) const
        {
            SerializeWriteParams params = *this;
            params._compression         = codec;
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
        [[nodiscard]] constexpr CompressionCodecType             getCompression() const { return _compression; }

    private:
        const vector<SchemaOrphanValue>* _pListUnknown{ nullptr };
        uint32                           _version{ 0 };
        uint8                            _indentSpaces{ 0 };
        CompressionCodecType             _compression{}; ///< 0 = `CompressionCodecType::None`(앞선언이라 열거자 이름을 쓸 수 없다)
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
     *          알리지 않고, 범위 밖 값을 "JSON 이 아니다" 로 알린다(C-60). 부르는 쪽의 한 모양: `NotParsed` 만 바로 돌아간다(모은 것이 없다).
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

    /**
     * @enum SchemaOrphanPolicy
     * @brief 버전은 같은데 모르는 필드(orphan)만 있을 때 통과시킬지 정합니다. 포맷마다 답이 다르고, 그것이 계약입니다.
     *
     * @details - 텍스트(XML, JSON)는 `Ignore` 다. 모르는 필드를 건너뛰고 아는 필드는 읽어 성공한다. 손으로 고치고 버전 관리에서
     *            병합하는 저작 파일이라, 지운 PROPERTY 하나나 오타 하나로 씬, 프리팹, 머티리얼이 통째로 안 읽히면 안 된다. 언리얼의 태그
     *            직렬화(`FPropertyTag` 는 이름으로 찾고 모르는 태그는 크기만큼 건너뛴다)와 유니티 YAML(모르는 필드는 버린다)이 같은 규칙이다.
     *            건너뛴 필드는 조용히 넘어가지 않는다. `SchemaReadUtil::finishVersionedRead` 가 타입과 필드 이름을 담아 로드마다 한 번 경고한다.
     *          - 바이너리는 `Reject` 다. 쿠커나 같은 빌드가 쓴 산출물이라, 모르는 필드가 있다는 것은 스키마가 바뀌었다는 뜻이다. 모르는
     *            필드가 있으면 실패한다. 언리얼 쿠킹 패키지가 버전(`FPackageFileSummary` 의 버전)이 다르면 로드를
     *            거절하는 것과 같다. 오브젝트 상태처럼 지운 필드를 버려도 되는 호출부는 컨텍스트로 그렇게 말한다
     *            (`SerializeContext::setAllowUnknownProperties`, 그때 바이너리도 `Ignore`). 버전이 다르면 그래도 거절한다.
     *          고정하는 테스트: `SchemaMigrateTest.OrphanPolicyDropsWithAWarningOrRejects`.
     */
    ENUM()
    enum class SchemaOrphanPolicy : uint8
    {
        Ignore, ///< orphan 은 버리고(경고하고) 성공으로 봅니다. XML 과 JSON 이 쓰며, 사람이 고치는 저작 파일입니다.
        Reject, ///< orphan 이 있으면 실패합니다. 바이너리가 쓰며, 스키마가 바뀐 것이 확실합니다.
    };

    /** @brief JSON/XML 루트에 기록하는 스키마 버전 키입니다. */
    inline constexpr const utf8* kSchemaVersionKey = "_schemaVersion";

    /**
     * @enum SchemaVersionSource
     * @brief 버전 번호를 어디서 얻는지 나타냅니다. 포맷마다 다릅니다.
     */
    ENUM()
    enum class SchemaVersionSource : uint8
    {
        Stream,  ///< 본문 앞에서 따로 읽어 옵니다(Binary). 공통 절차에 들어올 때 이미 채워져 있습니다.
        Payload, ///< 본문 안의 필드입니다(JSON/XML 의 `_schemaVersion`). soft 역직렬화가 알려 줍니다.
    };

    /**
     * @brief 공통 절차가 포맷에 맡기는 유일한 일입니다. 본문을 읽어 값과 orphan 을 채웁니다.
     * @details 인자는 (대상 객체의 주소, 그 타입, orphan 수집함, 버전 출력)입니다. 버전을 본문에서 얻지 않는
     *          포맷(Binary)은 마지막 인자를 건드리지 않습니다.
     */
    using SoftDeserializeFunction = Delegate<bool( MutableObjectAddress, const TypeInfo&, vector<SchemaOrphanValue>&, uint32& )>;

    /** @brief 본문 안에 판을 적는 형식(JSON · XML)의 소프트 읽기입니다. 인자는 (대상, 타입, orphan 수집함, `_schemaVersion` 출력)입니다. */
    using PayloadSoftReadFunction = Delegate<SerializeReadResult( MutableObjectAddress, const TypeInfo&, vector<SchemaOrphanValue>&, uint32& )>;

    /** @brief 세 포맷(XML · JSON · 바이너리)이 함께 쓰는 버전 읽기 · 강제 변환 · 스크래치 인스턴스입니다. */
    struct SW_API SchemaReadUtil
    {
        // ------------------------------------------------------------------------------
        // 2) 스크래치 인스턴스: 임시 버퍼 생성과 파괴
        //    $ctor 가 있으면 placement new 와 _destroyInstance 를 쓰고, 없으면 멤버별로 처리한다
        // ------------------------------------------------------------------------------
        /**
         * @brief 임시 스크래치 버퍼를 만듭니다.
         * @details `$ctor` 가 있으면 객체 전체를 placement new 로 만들고 `_destroyInstance` 로 짝을 맞춰 파괴한다.
         *          없으면 0 으로 채운 버퍼에서 멤버별로 만든다. 컨테이너, string, hashed_string, reflected_atomic<bool>, TagID 와
         *          `$ctor` 가 있는 중첩 REFLECT 타입만 생성하고 파괴하며, 나머지는 0 인 채로 둔다.
         */
        static void* createScratchInstance( const TypeInfo& typeInfo, vector<uint8>& listStorage );

        /** @brief 스크래치 인스턴스를 파괴합니다. */
        static void destroyScratchInstance( void* pInstance, const TypeInfo& typeInfo );

        /**
         * @brief 버전 읽기(`SerializeReadParams::versioned`)의 마지막 단계입니다. 읽은 판이 현재 판과 정확히 같은지, orphan 이 정책(@p orphanPolicy)에 맞는지 판정합니다.
         * @details soft 역직렬화가 끝난 뒤의 공통 로직이다. 세 포맷 모두 `SchemaReadUtil::runVersionedDeserialize` 를 거쳐 여기로 온다. 판이 다르면 이관하지 않고
         *          오류를 알린 뒤 false 이다. 판이 같을 때 `Reject` 정책이면 orphan 이 하나라도 있으면 false 이다.
         *          orphan 의 운명이 정해지는 유일한 곳이기도 하다. 로드가 성공으로 끝나는데 남은 orphan(읽지 못한 값, 타입에 없는 필드)은
         *          버려진 것이므로, 타입 이름과 필드 이름을 담아 로드마다 한 번 경고한다. JSON 과 XML 의 Ignore 정책도 여기서 알린다
         *          (숫자 필드의 "abc" 가 말없이 기본값으로 남지 않게 하려는 것이다).
         */
        [[nodiscard]] static bool finishVersionedRead( uint32 fromVersion, uint32 currentVersion, const TypeInfo& typeInfo, const vector<SchemaOrphanValue>& listOrphan,
                                                       SchemaOrphanPolicy orphanPolicy );

        // ------------------------------------------------------------------------------
        // 3) 강제 변환: 바이너리와 텍스트 강제 변환
        // ------------------------------------------------------------------------------
        /**
         * @brief 기록 타입과 대상 타입이 값으로만 옮기는 쌍인지 확인합니다. 기록 타입을 아는 스칼라에서 다른 스칼라나 문자열로, 또는 기록 타입이 다른 enum 인 경우입니다.
         * @details 이 쌍은 `SchemaReadUtil::tryCoerceBinaryPayload` 가 기록 값의 텍스트(스칼라는 수, enum 은 열거자 이름)를 대상 타입으로 다시 읽어 옮기고, 못 옮기면 실패한다.
         *          부르는 쪽은 그 실패 뒤에 제 타입으로 다시 읽으면 안 된다. 크기가 같은 스칼라는 비트가 그대로 재해석되고, enum 의 이름 해시는 수로 읽힌다.
         * @param wireTypeName 기록 타입. 비어 있으면(모름) false 입니다.
         */
        static bool isValueOnlyCoercion( const hashed_string& targetTypeName, const hashed_string& wireTypeName );

        /**
         * @brief 바이너리 페이로드를 대상 타입으로 강제 변환해 봅니다(int32↔string 등).
         * @details 기록 타입을 아는 스칼라(정수, 실수, bool)를 다른 스칼라나 문자열로 바꿀 때는 값으로 옮긴다
         *          (`SchemaReadUtil::isValueOnlyCoercion`). 기록 타입의 텍스트를 대상 타입으로 다시 읽으므로 JSON, XML 과 같은 규칙이고,
         *          float32 1.5 → int32 처럼 텍스트가 맞지 않으면 실패한다. 기록 타입이 다른 enum 이면 그 enum 으로 읽어 열거자 이름(문자열)으로
         *          옮긴다. XML 이 이름을 적어 두는 것과 같은 결과다(문자열이면 이름, 같은 이름을 가진 enum 이면 그 열거자, 정수면 실패).
         *          그 밖에는 제 타입으로 끝까지 읽히는지 보고, 길이 접두가 크기와 맞는 글 blob 을 숫자 · 문자열로 옮긴다. 크기가 같은 POD 를 재해석하지 않는다.
         * @param value 값 하나 자체의 주소입니다(프로퍼티 값 위치 — 객체 주소가 아니다). 객체 주소(`MutableObjectAddress`)는 컴파일되지 않습니다.
         * @param wireTypeName 그 payload 를 쓸 때의 타입입니다(`SchemaReadUtil::findWireTypeName`). 비어 있으면(모름) 바이트의 뜻을 모르므로 `FieldFailed` 입니다.
         *                     크기만으로는 정수와 실수를 가를 수 없어(`sizeof(float32) == sizeof(int32)`) 짐작하지 않는다.
         * @param wireVersion 그 payload 를 적은 버전입니다(스트림 머리나 orphan 이 가지고 있습니다).
         * @return 적용에 성공하면 `Read`, 옮기지 못하면 `FieldFailed` 입니다. 대상이 구조체이고 그 안에 객체째 실패여야 할 것(금지된 필드)이 있으면
         *         다른 방법을 더 해 보지 않고 `ObjectRejected` 입니다(`ValueSerializer::deserializeValueBinary`).
         * @warning 비트필드 프로퍼티의 값 주소(그 바이트)를 넘기면 bool 이 같은 바이트의 다른 플래그까지 덮습니다. 프로퍼티는 `SchemaReadUtil::tryCoercePropertyBinary` 로 옮깁니다.
         */
        [[nodiscard]] static FieldReadResult tryCoerceBinaryPayload( MutableValueAddress value, const hashed_string& targetTypeName,
                                                                     const uint8* pPayload, size_t payloadSize,
                                                                     const SerializeContext& context,
                                                                     const hashed_string&    wireTypeName,
                                                                     BinaryWireVersion       wireVersion = kCurrentBinaryWireVersion );

        /**
         * @brief 기록 타입이 다른 바이너리 페이로드를 프로퍼티 하나에 강제 변환해 씁니다(`SchemaReadUtil::tryCoerceBinaryPayload` 의 프로퍼티 판). @p instance 는 프로퍼티를 가진 객체의 주소입니다.
         * @details 비트필드는 주소를 가질 수 없어 임시 bool 에 옮긴 뒤 그 비트만 씁니다(`PropertySerializer::applyPropertyBinary` 와 같다). 예전에는 태그 스트림
         *          읽기가 `getRawPointer` 로 그 바이트 주소를 꺼내 bool 을 통째로 써, 같은 바이트의 다른 비트필드가 지워졌다.
         * @return `SchemaReadUtil::tryCoerceBinaryPayload` 와 같습니다.
         */
        [[nodiscard]] static FieldReadResult tryCoercePropertyBinary( const PropertyInfo& prop, MutableObjectAddress instance, const uint8* pPayload, size_t payloadSize,
                                                                      const SerializeContext& context, const hashed_string& wireTypeName, BinaryWireVersion wireVersion );

        /**
         * @brief 바이너리 태그의 기록 타입 해시를 이름으로 바꿔 반환합니다. 등록된 타입(원본 이름) 또는 enum(정규 이름)이며, 모르면 빈 이름입니다.
         * @details 타입과 enum 이 한 해시 표(`TypeRegistry::findWireTypeNameByHash`)에 있다. 기록 타입을 몰라 크기로 짐작하면 열거자 이름
         *          해시(4 바이트)가 int32 나 float32 로 그대로 읽힌다.
         */
        static hashed_string findWireTypeName( uint32 wireTypeHash );

        /**
         * @brief 텍스트 토큰을 대상 타입으로 파싱합니다(따옴표 제거, 숫자와 문자열 사이의 강제 변환).
         * @details 쓰는 곳은 값 하나 자체의 주소입니다(`MutableValueAddress`). 프로퍼티 값에 쓰려면 `SchemaReadUtil::applyPropertyTextCoerced` 를 씁니다(비트필드는 값 주소가 없습니다).
         */
        [[nodiscard]] static bool parseTextValueCoerced( MutableValueAddress value, const hashed_string& typeName, string_view valueString,
                                                         const SerializeContext& context );

        /** @brief `SchemaReadUtil::parseTextValueCoerced` 의 묶음 판입니다 — @p pBinding 은 @p typeName 에 묶은 사실(프로퍼티 · 컨테이너 원소 · 키)이고 nullptr 이면 이름으로 찾습니다. */
        [[nodiscard]] static bool parseTextValueCoerced( MutableValueAddress value, const hashed_string& typeName, const ReflectValueBinding* pBinding, string_view valueString,
                                                         const SerializeContext& context );

        /**
         * @brief 텍스트를 프로퍼티 하나에 강제 변환해 씁니다(`SchemaReadUtil::parseTextValueCoerced` 의 프로퍼티 판). @p instance 는 프로퍼티를 가진 객체의 주소입니다.
         * @details 비트필드는 값 주소가 없어(`PropertyInfo::getRawPointer`) 임시 bool 에 읽은 뒤 그 비트만 씁니다.
         * @return 읽지 못하거나 값 주소가 없으면 false 이고 값은 그대로입니다.
         */
        [[nodiscard]] static bool applyPropertyTextCoerced( const PropertyInfo& prop, MutableObjectAddress instance, string_view valueString,
                                                            const SerializeContext& context );

        /**
         * @brief 버전 읽기(`SerializeReadParams::versioned`)의 공통 절차입니다. 세 포맷이 함께 씁니다.
         *
         * @param streamVersion `SchemaVersionSource::Stream` 이면 본문 앞에서 이미 읽은 판입니다. `Payload` 면 쓰지 않습니다(판은 soft 읽기가 본문에서 낸다).
         * @return 판이 @p currentVersion 과 같고 읽었으면 true 입니다. 읽은 판은 돌려주지 않는다 — 성공이면 @p currentVersion 이고, 다른 판의 거절은 `Schema.VersionMismatch` 로그가 판을 적는다.
         * @param softDeserialize (대상, 타입, orphan 수집함, 버전 출력)을 받아 성공 여부를 반환합니다.
         *                        `Stream` 포맷은 버전 출력을 건드리지 않습니다.
         * @details 처리 순서는 다음과 같다. 현재 타입으로 soft 역직렬화하고, 버전을 확정한 다음 `SchemaReadUtil::finishVersionedRead` 를 부른다.
         *          판이 현재 판과 다르면 이관하지 않고 실패한다.
         */
        [[nodiscard]] static bool runVersionedDeserialize( uint32 streamVersion, MutableObjectAddress instance, const TypeInfo& typeInfo,
                                                           uint32 currentVersion, SchemaVersionSource versionSource, SchemaOrphanPolicy orphanPolicy,
                                                           const SoftDeserializeFunction& softDeserialize );

        /**
         * @brief JSON · XML `deserialize` 의 버전 읽기(`SerializeReadParams::versioned`)입니다. `SchemaReadUtil::runVersionedDeserialize` 를 부르고 결과를 `SerializeRead` 로 가릅니다.
         * @details orphan 정책은 엄격도가 정한다. `Soft` 는 경고하고 버리고(`SchemaOrphanPolicy::Ignore`), `Strict` 는 거절한다(`Reject`).
         * @return 본문을 못 읽었으면 `NotParsed`, 판이 다르면 `VersionMismatch`, 판은 같은데 읽지 못했으면 `Rejected` 입니다.
         */
        [[nodiscard]] static SerializeRead runPayloadVersionedRead( MutableObjectAddress instance, const TypeInfo& typeInfo, const SerializeReadParams& params,
                                                                    const PayloadSoftReadFunction& softRead );
    };

} // namespace sw
