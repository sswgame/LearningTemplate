/**
 * @file BinarySerializer.h
 * @brief TypeInfo 기반 콤팩트 바이너리 직렬화 · 역직렬화입니다.
 */
#pragma once
#include "Engine/EngineMinimal.h"
#include "Engine/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"

namespace sw
{
    struct TypeInfo;

    class Archive;

    /**
     * @brief `BinarySerializer::serialize` 의 모드입니다. 기본값은 머리 없는 태그 스트림입니다.
     * @details 버전 머리(uint32)와 이 빌드가 모르는 칸 다시 싣기를 함께 고를 수 있다. 바이트 배치는 머리 · 본문 · 모르는 칸 차례다.
     */
    class BinaryWriteOptions
    {
    public:
        constexpr BinaryWriteOptions()
            : _bVersionHeader( 0 ) {}

        /** @brief 본문 앞에 버전 머리 @p version 을 붙입니다(`BinaryReadOptions::versioned` 가 읽는 배치). */
        [[nodiscard]] static constexpr BinaryWriteOptions versioned( const uint32 version )
        {
            BinaryWriteOptions options;
            options._version        = version;
            options._bVersionHeader = 1;
            return options;
        }

        /**
         * @brief 읽을 때 담아 둔 이 빌드가 모르는 칸(@p listUnknown, 소프트 읽기의 orphan 중 이름이 빈 것)을 받은 바이트 그대로 본문 뒤에 싣습니다.
         * @details 영속 레코드를 옛 빌드가 고쳐 다시 써도 새 빌드가 더한 칸의 값이 남는다(언리얼 `FPropertyTag` 보관, protobuf unknown fields 와 같은 자리).
         *          아는 이름의 칸 · 읽지 못한 아는 칸(이름이 있다) · 다른 와이어 버전의 값은 싣지 않고 오류 로그와 false 입니다. @p listUnknown 은 쓰기가 끝날 때까지 살아 있어야 합니다.
         */
        [[nodiscard]] BinaryWriteOptions withUnknown( const vector<SchemaOrphanValue>& listUnknown ) const
        {
            BinaryWriteOptions options = *this;
            options._pListUnknown      = &listUnknown;
            return options;
        }
        /** @brief 임시 목록은 받지 않습니다 — 옵션이 주소만 들어, 옵션을 담아 둔 뒤 쓰면 사라진 목록을 읽습니다. */
        BinaryWriteOptions withUnknown( vector<SchemaOrphanValue>&& ) const = delete;

        [[nodiscard]] constexpr bool                             hasVersionHeader() const { return _bVersionHeader != 0; }
        [[nodiscard]] constexpr uint32                           getVersion() const { return _version; }
        [[nodiscard]] constexpr const vector<SchemaOrphanValue>* getUnknown() const { return _pListUnknown; }

    private:
        const vector<SchemaOrphanValue>* _pListUnknown{ nullptr };
        uint32                           _version{ 0 };
        uint8                            _bVersionHeader : 1;
    };

    /**
     * @brief `BinarySerializer::deserialize` 의 모드입니다. 기본값은 머리 없는 스트림을 엄격하게 읽기입니다.
     * @details 만드는 함수로만 조합을 고른다. 소프트 읽기의 orphan 은 부르는 쪽이 받거나(`soft`), 버전 읽기가 정책으로 판정한다(`versioned( …, Soft )`) — 받을 곳 없이 버리는 조합은 없다.
     */
    class BinaryReadOptions
    {
    public:
        /** @brief 머리 없는 스트림을 엄격하게 읽습니다. 실패해도 이미 쓴 프로퍼티는 되돌리지 않으므로 임시 객체에 읽습니다. */
        constexpr BinaryReadOptions()
            : _bVersionHeader( 0 ) {}

        /**
         * @brief 머리 없는 스트림을 소프트로 읽고 orphan 을 @p outListOrphan 에 모읍니다. orphan 의 판단은 부르는 쪽이 합니다.
         * @details 읽지 못한 필드도 payload 크기만큼 건너뛴다. 기록 타입이 같은데 payload 를 끝까지 읽지 못한 필드는 이관하지 않고 orphan 이다(엄격 읽기와 같은 판정).
         */
        [[nodiscard]] static BinaryReadOptions soft( vector<SchemaOrphanValue>& outListOrphan )
        {
            BinaryReadOptions options;
            options._strictness     = ReadStrictness::Soft;
            options._pOutListOrphan = &outListOrphan;
            return options;
        }
        /** @brief 임시 목록은 받지 않습니다 — 읽은 orphan 을 부르는 쪽이 볼 수 없습니다. */
        static BinaryReadOptions soft( vector<SchemaOrphanValue>&& ) = delete;

        /**
         * @brief 버전 머리가 @p expectedVersion 과 정확히 같을 때만 본문을 읽습니다(이관하지 않는다). 다르면 `VersionMismatch` 입니다.
         * @details `Strict` 는 혼합 빌드 메시지 · 캐시가 쓴다. 모르는 이름 · 읽지 못한 필드는 컨텍스트의 두 깃발이 정하고 중첩 구조체까지 같은 정책이다. 기본 컨텍스트를 받지 않는다 — 부르는 쪽이 정책을 고른다.
         *          `Soft` 는 영속 상태가 쓴다. orphan 이 하나라도 있으면 거절하고(`SchemaOrphanPolicy::Reject`), 컨텍스트가 두 깃발을 모두 켰을 때만 버린다. 다른 판은 `Schema.VersionMismatch` 로그가 판을 적는다.
         */
        [[nodiscard]] static constexpr BinaryReadOptions versioned( const uint32 expectedVersion, const ReadStrictness strictness )
        {
            BinaryReadOptions options;
            options._strictness      = strictness;
            options._expectedVersion = expectedVersion;
            options._bVersionHeader  = 1;
            return options;
        }

        [[nodiscard]] constexpr ReadStrictness             getStrictness() const { return _strictness; }
        [[nodiscard]] constexpr bool                       hasVersionHeader() const { return _bVersionHeader != 0; }
        [[nodiscard]] constexpr uint32                     getExpectedVersion() const { return _expectedVersion; }
        [[nodiscard]] constexpr vector<SchemaOrphanValue>* getOrphanOutput() const { return _pOutListOrphan; }

    private:
        vector<SchemaOrphanValue>* _pOutListOrphan{ nullptr };
        uint32                     _expectedVersion{ 0 };
        ReadStrictness             _strictness{ ReadStrictness::Strict };
        uint8                      _bVersionHeader : 1;
    };

    /** @brief `BinarySerializer::deserialize` 의 결과입니다. */
    enum class [[nodiscard]] BinaryReadResult : uint8
    {
        Read,            ///< 읽었습니다
        NotParsed,       ///< 스트림이 비었거나 깨졌습니다(머리 · 태그 · 크기). 소프트 읽기면 orphan 은 모이지 않았습니다
        Rejected,        ///< 엄격 읽기가 실패했거나, 소프트 읽기가 본문을 읽었으나 값이 계약을 어겼습니다(범위 밖 · 금지된 필드 · 버전 읽기의 orphan)
        VersionMismatch, ///< 버전 머리가 기대한 값과 다릅니다
    };

    /** @brief `BinarySerializer::deserialize` 가 읽은 결과와 버전 머리입니다. */
    struct [[nodiscard]] BinaryRead
    {
        BinaryReadResult _result{ BinaryReadResult::NotParsed };
        uint32           _readVersion{ 0 }; ///< 읽은 버전 머리입니다. 머리 없는 읽기이거나 머리가 잘렸으면 0 입니다

        [[nodiscard]] constexpr bool isRead() const { return _result == BinaryReadResult::Read; }
    };

    /**
     * @class BinarySerializer
     * @brief TypeInfo 로 객체를 콤팩트 바이너리 버퍼에 쓰고 읽습니다.
     * @details 쓰기 · 읽기 입구는 하나씩이고 버전 머리 · 모르는 칸 보존 · 엄격도는 인자(`BinaryWriteOptions` · `BinaryReadOptions`)로 고른다.
     *          언리얼 `FArchive` 가 형식 하나에 `ArIsSaveGame` 같은 깃발을 싣는 자리이고, 유니티 `JsonUtility.ToJson( obj, prettyPrint )` 처럼 모드를 이름이 아니라 인자로 받는다.
     *          스트림은 프로퍼티마다 이름 해시와 기록 타입을 싣는 자기 기술형이라 스키마가 바뀐 뒤에도 읽습니다.
     *          쿠킹 상태(`SerializeContext::setSchemaLayout`)만 태그를 뺀 배치 스트림입니다 — 머리에 배치 해시(`TypeInfo::getSchemaLayoutHash`)를 싣고 프로퍼티 차례로
     *          크기와 값만 잇습니다. 해시가 다르면 읽지 않고 오류입니다(다시 쿠킹한다). 읽기는 배치를 켠 문맥(쿠킹 상태를 읽는 오브젝트 상태)에서만 머리로 두 꼴을 가리고,
     *          중첩 객체는 자기 머리를 가집니다. 같은 빌드끼리 주고받는 짧은 바이트는 스키마 결합형(`LayoutSerializer`)을 씁니다. 압축은 `Archive::serializeCompressedObject` 가 맡습니다.
     *          빌드가 섞인 서버끼리의 메시지와 캐시도 이 형식이므로, 인코딩 버전(`kCurrentBinaryWireVersion`)을 올릴 때는
     *          한 배포 동안 옛 버전도 읽어야 합니다. 이 빌드는 지금 버전 하나만 읽으므로 그냥 올리면 섞인 동안 모든 버스 메시지와 캐시 레코드를 읽지 못합니다.
     */
    class SW_API BinarySerializer
    {
    public:
        /**
         * @brief 객체를 콤팩트 바이너리로 @p outListBuffer 끝에 씁니다.
         * @return 프로퍼티 값 하나라도 실을 수 없으면(`ValueSerializer::serializeValueBinary`) 그 자리에서 멈추고 오류를 알리며 false 입니다. 그때 @p outListBuffer 는 쓰면 안 됩니다.
         */
        [[nodiscard]] static bool serialize( const void* pInstance, const TypeInfo& typeInfo, vector<uint8>& outListBuffer, const BinaryWriteOptions& options = {},
                                             const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /** @brief Archive 끝에 씁니다. 실패하면 아무것도 싣지 않고 @p outArchive 를 오류 상태로 두며 false 입니다. */
        [[nodiscard]] static bool serialize( const void* pInstance, const TypeInfo& typeInfo, Archive& outArchive, const BinaryWriteOptions& options = {},
                                             const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /**
         * @brief 바이너리에서 객체를 읽습니다. 실패해도 되돌리지 않습니다 — 실패하기 전까지 읽은 프로퍼티는 이미 써진 채로 남습니다.
         * @details 맨 바깥 객체를 읽는 쪽이 부릅니다. 금지된 필드(안쪽 구조체 칸 · 컨테이너 원소인 구조체 · 컴포넌트 포함)가 있거나 읽지 못한 필드를 되돌리지 못하면
         *          엄격도와 상관없이 `Rejected` 입니다(XML · JSON 과 같다).
         */
        static BinaryRead deserialize( void* pInstance, const TypeInfo& typeInfo, const uint8* pData, size_t dataSize, const BinaryReadOptions& options = {},
                                       const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /**
         * @brief Archive 의 현재 자리에서 객체를 읽고, 읽었으면 읽기 자리를 그 객체 끝으로 옮깁니다.
         * @details 스트림이 스스로 끝을 알므로 같은 Archive 에 이어 쓴 것을 차례로 읽습니다. 읽지 못하면 자리는 그대로입니다.
         */
        static BinaryRead deserialize( void* pInstance, const TypeInfo& typeInfo, Archive& inArchive, const BinaryReadOptions& options = {},
                                       const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
    };

} // namespace sw
