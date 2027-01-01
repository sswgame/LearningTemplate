/**
 * @file JSONSerializer.h
 * @brief TypeInfo 리플렉션 기반 JSON 직렬화 · 역직렬화입니다.
 * @note 리플렉션이 아닌 콘텐츠(테이블, 툴)는 Serialization/JSON/JSONDocument 를 씁니다.
 */
#pragma once

#include "Core/CoreFwd.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/SerializeReadParams.h"

namespace sw
{
    enum class FieldReadResult : uint8;

    struct PropertyInfo;
    struct SourceContractErrors;
    struct TypeInfo;

    /**
     * @class JSONSerializer
     * @brief TypeInfo 리플렉션으로 JSON 을 쓰고 읽습니다.
     */
    class SW_API JSONSerializer
    {
    public:
        // ------------------------------------------------------------------------------
        // 1) 직렬화 / 역직렬화: 입구는 쓰기 · 읽기 하나씩이고 모드는 옵션(`SerializeWriteParams` · `SerializeReadParams`)이다(바이너리 · XML 과 같다)
        // ------------------------------------------------------------------------------
        /**
         * @brief 객체를 JSON 으로 씁니다. 기본은 한 줄이고 들여쓰기는 `SerializeWriteParams::withIndent`, 버전 머리는 첫 키 `_schemaVersion` 입니다.
         * @details 스칼라는 프로퍼티 키의 값으로 씁니다. 시퀀스는 배열(`"_listScore":[1,2]`), 맵은 오브젝트(`"_stat":{"a":1}`)입니다.
         * @return 문자열 칸에 잘못된 UTF-8 이 있으면 오류입니다(`JSONDocument::dump`, 타입 이름을 세부에 붙인다). 모르는 칸(`withUnknown`)을 주면 쓰지 않고 오류입니다(바이너리만 싣는다).
         *         빈 글을 실패 표시로 쓰지 않는다. 세이브를 빈 파일로 덮지 않게 하려는 것이다.
         */
        [[nodiscard]] static expected<string> serialize( const void* pInstance, const TypeInfo& typeInfo, const SerializeWriteParams& params = {},
                                                         const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /**
         * @brief JSON 글에서 객체를 읽습니다. 모드는 @p params 가 고릅니다.
         * @details 엄격(기본): 모르는 키 · 읽지 못한 값 · 범위 밖 값 · 빠진 필수 칸(`PROPERTY( Required )`) · 겹친 열쇠를 모두 오류 로그로 알리고(`StrictReadResult::report`) 하나라도 있으면 `Rejected` 입니다.
         *          층을 겹쳐 읽는 쪽(설정)은 소프트로 읽고 다 겹친 뒤에 `collectSourceErrors` 로 본다.
         *          소프트(`SerializeReadParams::soft`): 본문이 JSON 객체가 아니면 `NotParsed`, 범위 밖 값이 있으면 `Rejected`(orphan 은 끝까지 모은다)입니다.
         *          읽지 못한 필드는 orphan 으로 넘어가고 읽기 전 값으로 남습니다(`ObjectReadSession`). 되돌릴 수 없으면(읽다 만 소유 포인터 목록) 그 자리에서 `Rejected` 입니다.
         *          안쪽(구조체 칸, 컨테이너 원소인 구조체 · 컴포넌트)의 금지된 필드도 그 필드를 넘기지 않고 `Rejected` 입니다(`FieldReadResult::ObjectRejected`).
         *          버전(`SerializeReadParams::versioned`): `_schemaVersion` 이 기대한 판과 다르면 이관하지 않고 `VersionMismatch` 입니다.
         */
        static SerializeRead deserialize( void* pInstance, const TypeInfo& typeInfo, string_view jsonString, const SerializeReadParams& params = {},
                                          const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        /**
         * @brief @p object 에 적히지 않은 `PROPERTY( Required )` 칸과 겹친 열쇠를 경로(`_listBone[2]._parentIndex`)로 모읍니다.
         * @details 구조체 칸과 구조체 목록(배열)의 원소 안으로 들어간다. 필수 칸의 초기값은 형식일 뿐이라, 빠진 칸을 초기값으로 읽으면
         *          "적지 않음" 이 조용히 그럴듯한 값(루트 본의 부모 -1 같은)이 된다. @p prefix 는 경로 앞부분이다(최상위는 빈 값).
         */
        static void collectSourceErrors( const JSONValue& object, const TypeInfo& typeInfo, SourceContractErrors& outErrors, const string& prefix = string() );

        /** @brief JSON 을 절대 경로에 씁니다. 옵션은 `serialize` 와 같고 기본은 4 칸 들여쓰기입니다. */
        [[nodiscard]] static bool saveToFile( const AbsolutePath& absPath, const void* pInstance, const TypeInfo& typeInfo,
                                              const SerializeWriteParams& params  = SerializeWriteParams().withIndent( 4 ),
                                              const SerializeContext&     context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        // 에셋 id 로 읽는 입구는 두지 않는다(`XMLSerializer` 와 같다). 데이터 에셋은 `ReflectedXMLFile` 한 길로 읽혀야 검사 · 실패 뒤 되돌리기를 건너뛰지 않는다.

        /**
         * @brief 구조체 칸 값 하나를 다른 글 값(XML 속성 · 맵 키 · 표시 글) 안에 넣을 한 줄 JSON 으로 씁니다(`ValueSerializer`).
         * @details 읽기는 `deserialize` 입니다. 그 글을 받는 쪽은 실패를 올릴 길이 없어 잘못된 UTF-8 은 U+FFFD 로 바꿔 쓰고 오류로 알립니다.
         */
        static string writeNestedText( const void* pInstance, const TypeInfo& typeInfo, const SerializeContext& context );

        /** @brief JSONValue 객체에 리플렉션 필드를 씁니다. destination 은 객체여야 합니다. */
        static void writeObject( JSONValue destination, const void* pInstance, const TypeInfo& typeInfo,
                                 const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        /**
         * @brief JSONValue 객체에서 리플렉션 필드를 읽습니다.
         * @return 금지된 필드가 있거나 읽지 못한 필드를 되돌리지 못하면(안쪽 구조체 · 컨테이너 원소 포함) `ObjectRejected` 입니다.
         *         객체가 아니거나, 엄격 읽기(@p pOutListOrphan 없음)에서 읽지 못한 필드가 있거나, 선언된 범위 밖이면 `FieldFailed` 입니다(`FieldReadResult`).
         */
        [[nodiscard]] static FieldReadResult readObject( JSONValue source, void* pInstance, const TypeInfo& typeInfo,
                                                         vector<SchemaOrphanValue>* pOutListOrphan = nullptr, uint32* pOutVersion = nullptr,
                                                         const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /** @brief 값 @p field 를 칸 @p prop 하나로 읽습니다(`JSONFields` 처럼 키 규칙을 따로 두는 읽기가 쓴다). 스칼라 · 열거 · 비트 필드 · 컨테이너를 받습니다. */
        [[nodiscard]] static FieldReadResult readField( const JSONValue& field, const PropertyInfo& prop, void* pInstance,
                                                        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        /** @brief `readField` 의 짝입니다 — 칸 @p prop 하나를 객체 @p parent 의 @p keyName 키에 씁니다. 빈 optional · 빈 원문 칸은 키를 쓰지 않습니다. 구조체 값 · 원소는 칸 이름 키로 씁니다(`writeObject`). */
        static void writeField( const JSONValue& parent, string_view keyName, const PropertyInfo& prop, const void* pInstance,
                                const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
    };

} // namespace sw
