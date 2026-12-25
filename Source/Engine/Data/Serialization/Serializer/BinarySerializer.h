/**
 * @file BinarySerializer.h
 * @brief TypeInfo 기반 콤팩트 바이너리 직렬화 · 역직렬화입니다.
 */
#pragma once
#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"

namespace sw
{
    enum class FieldReadResult : uint8;

    struct TypeInfo;

    class Archive;
    class SecretBytes;

    /**
     * @class BinarySerializer
     * @brief TypeInfo 로 객체를 콤팩트 바이너리 버퍼에 쓰고 읽습니다.
     * @details 쓰기 · 읽기 입구는 하나씩이고 버전 머리 · 모르는 칸 보존 · 엄격도는 인자(`SerializeWriteParams` · `SerializeReadParams`)로 고른다.
     *          언리얼 `FArchive` 가 형식 하나에 `ArIsSaveGame` 같은 깃발을 싣는 자리이고, 유니티 `JsonUtility.ToJson( obj, prettyPrint )` 처럼 모드를 이름이 아니라 인자로 받는다.
     *          스트림은 프로퍼티마다 이름 해시와 기록 타입을 싣는 자기 기술형이라 스키마가 바뀐 뒤에도 읽습니다.
     *          쿠킹 상태(`SerializeContext::setSchemaLayout`)만 태그를 뺀 배치 스트림입니다 — 머리에 배치 해시(`TypeInfo::getSchemaLayoutHash`)를 싣고 프로퍼티 차례로
     *          크기와 값만 잇습니다. 해시가 다르면 읽지 않고 오류입니다(다시 쿠킹한다). 읽기는 배치를 켠 문맥(쿠킹 상태를 읽는 오브젝트 상태)에서만 머리로 두 꼴을 가리고,
     *          중첩 객체는 자기 머리를 가집니다. 같은 빌드끼리 주고받는 짧은 바이트는 스키마 결합형(`LayoutSerializer`)을 씁니다. 압축은 아카이브 섹션(`Archive::serializeObject` + `SerializeWriteParams::withCompression`)이 맡습니다.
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
        [[nodiscard]] static bool serialize( const void* pInstance, const TypeInfo& typeInfo, vector<uint8>& outListBuffer, const SerializeWriteParams& params = {},
                                             const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /**
         * @brief 비밀 칸(`Secret32` · `SecretText`)을 품은 객체를 @p outBytes 에 씁니다(저장소 레코드 · 캐시 값). @p outBytes 의 앞 값은 지웁니다.
         * @details 값 처리기(`SerializeContext::BinaryWriteFunction`)는 vector 에 덧붙이고, vector 는 늘 때 옛 블록을 지우지 않고 놓는다. 그래서 @p maxSize 까지 미리 잡은 블록 하나에 써서
         *          쓰는 동안 늘지 않게 하고, 다 쓴 뒤 그 블록을 지운다. 크기가 @p maxSize 를 넘으면 오류 로그와 false 이며 @p outBytes 는 빈다.
         *          그 경우 블록이 한 번 늘며 앞부분이 지워지지 않고 놓일 수 있다 — 상한은 받는 저장소의 크기 상한이라 그 객체는 어차피 쓸 수 없다.
         */
        [[nodiscard]] static bool serializeSecret( const void* pInstance, const TypeInfo& typeInfo, size_t maxSize, SecretBytes& outBytes, const SerializeWriteParams& params = {},
                                                   const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /** @brief 비밀 아카이브(`Archive::makeSecret`)에 쓰는 객체 하나의 상한입니다. 비밀을 싣는 본문은 저장소 레코드라 그 상한과 같다(`ServiceRecordUtil` 이 `OnlineLimit::kMaxRecordSize` 와 static_assert 로 묶는다). */
        static constexpr size_t kMaxSecretObjectSize = size_t{ 64 } * 1024;

        /**
         * @brief 아카이브 @p target 에 실을 객체 바이트를 씁니다. 비밀 아카이브면 `serializeSecret`(상한 `kMaxSecretObjectSize`)으로 @p outSecret 에, 아니면 @p outPlain 에 쓰고 쓴 쪽을 돌려줍니다.
         * @details 아카이브의 객체 쓰기는 실패한 쓰기가 반쯤 쓴 바이트를 남기지 않게 임시 버퍼를 거친다. 판 올림 단계가 새 본문(비밀 아카이브)에 객체를 쓸 때 그 버퍼에 비밀 칸 사본이 남지 않게 한다.
         * @return 쓰지 못하면 nullptr 입니다.
         */
        [[nodiscard]] static const vector<uint8>* serializeForArchive( const Archive& target, const void* pInstance, const TypeInfo& typeInfo, vector<uint8>& outPlain,
                                                                       SecretBytes& outSecret, const SerializeWriteParams& params, const SerializeContext& context );

        /** @brief Archive 끝에 씁니다. 실패하면 아무것도 싣지 않고 @p outArchive 를 오류 상태로 두며 false 입니다. */
        [[nodiscard]] static bool serialize( const void* pInstance, const TypeInfo& typeInfo, Archive& outArchive, const SerializeWriteParams& params = {},
                                             const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /**
         * @brief 바이너리에서 객체를 읽습니다. 실패해도 되돌리지 않습니다 — 실패하기 전까지 읽은 프로퍼티는 이미 써진 채로 남습니다.
         * @details 맨 바깥 객체를 읽는 쪽이 부릅니다. 금지된 필드(안쪽 구조체 칸 · 컨테이너 원소인 구조체 · 컴포넌트 포함)가 있거나 읽지 못한 필드를 되돌리지 못하면
         *          엄격도와 상관없이 `Rejected` 입니다(XML · JSON 과 같다).
         */
        static SerializeRead deserialize( void* pInstance, const TypeInfo& typeInfo, const uint8* pData, size_t dataSize, const SerializeReadParams& params = {},
                                          const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /**
         * @brief Archive 의 현재 자리에서 객체를 읽고, 읽었으면 읽기 자리를 그 객체 끝으로 옮깁니다.
         * @details 스트림이 스스로 끝을 알므로 같은 Archive 에 이어 쓴 것을 차례로 읽습니다. 읽지 못하면 자리는 그대로입니다.
         */
        static SerializeRead deserialize( void* pInstance, const TypeInfo& typeInfo, Archive& inArchive, const SerializeReadParams& params = {},
                                          const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /**
         * @brief 구조체 칸 값 하나의 본문을 @p pInstance 로 엄격하게 읽습니다(`ValueSerializer`). 객체째 실패(금지된 필드)는 `ObjectRejected` 로 올립니다.
         * @details 쓰기는 `serialize` 입니다. 길이 머리 · 이름 머리는 부르는 쪽이 붙입니다.
         */
        [[nodiscard]] static FieldReadResult readNested( void* pInstance, const TypeInfo& typeInfo, const uint8* pData, size_t dataSize, const SerializeContext& context );
    };

} // namespace sw
