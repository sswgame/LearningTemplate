/**
 * @file XMLSerializer.h
 * @brief TypeInfo 기반 XML 직렬화, 역직렬화입니다.
 * @note 리플렉션이 아닌 콘텐츠(테이블, 타일맵, 툴)는 Serialization/XML/XMLDocument 를 씁니다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/CoreFwd.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"

namespace sw
{
    struct TypeInfo;

    class XMLNode;
    class XMLDocument;

    /**
     * @class XMLSerializer
     * @brief TypeInfo 리플렉션으로 XML 을 쓰고 읽습니다.
     */
    class SW_API XMLSerializer
    {
    public:
        // ------------------------------------------------------------------------------
        // 직렬화 / 역직렬화: 입구는 쓰기 · 읽기 하나씩이고 모드는 옵션(`SerializeWriteParams` · `SerializeReadParams`)이다(바이너리 · JSON 과 같다)
        // ------------------------------------------------------------------------------
        /**
         * @brief 객체를 XML 로 씁니다. 루트 이름은 타입 이름이고 스칼라는 속성입니다. 버전 머리는 루트 속성 `_schemaVersion` 입니다.
         * @details 모든 칸을 씁니다 — 살아 있는 객체 위에 다시 읽는 글(되돌리기 · 붙여넣기)과 부모 · 자식을 견주는 글은 빠진 칸이 "그대로" 로 읽히면 안 된다. 파일에 적는 글만
         *          `SerializeWriteParams::withoutDefaults` 로 기본값과 같은 칸을 뺀다. 모르는 칸(`withUnknown`)을 주면 쓰지 않고 오류 로그와 빈 글입니다(바이너리만 싣는다).
         *          들여쓰기 옵션은 보지 않는다(문서 쓰기가 정한 하나).
         */
        static string serialize( const void* pInstance, const TypeInfo& typeInfo, const SerializeWriteParams& params = {},
                                 const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /**
         * @brief XML 문서에서 이름이 @p typeInfo 인 루트를 읽습니다. 모드는 @p params 가 고릅니다.
         * @details 문서를 읽지 못하거나 루트 이름이 타입 이름이 아니면(`Xml.WrongRoot`) `NotParsed` 입니다. 그 밖은 요소 판(`deserialize( …, const XMLNode& … )`)과 같습니다.
         */
        static SerializeRead deserialize( void* pInstance, const TypeInfo& typeInfo, string_view xmlString, const SerializeReadParams& params = {},
                                          const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        /**
         * @brief 부르는 쪽이 고른 요소 하나를 읽습니다. 요소의 이름은 보지 않습니다. 한 파일 안의 요소 하나를 소유하는 타입(`PackEngineSettings` 의 `<Engine>`)의 길입니다.
         * @details 엄격(기본): 모르는 칸 · 읽지 못한 값 · 범위 밖 값 · 빠진 필수 칸(`PROPERTY( Required )`)을 모두 오류 로그로 알리고(`StrictReadResult::report`) 하나라도 있으면 `Rejected` 입니다.
         *          소프트(`SerializeReadParams::soft`): 무효 노드면 `NotParsed`, 읽지 못한 칸이나 범위 밖 값이 있으면 `Rejected`(루트의 orphan 과 범위는 끝까지 본다)입니다.
         *          읽지 못한 필드는 orphan 으로 넘어가고 읽기 전 값으로 남습니다(`ObjectReadSession`, 컨테이너는 칸 원문 하나가 orphan 이다).
         *          되돌릴 수 없으면(읽다 만 소유 포인터 목록) 그 뒤를 읽지 않고 `Rejected` 입니다. 안쪽(구조체 칸, 컨테이너 원소인 구조체 · 컴포넌트)의
         *          금지된 필드도 그 칸을 넘기지 않고 `Rejected` 입니다(`FieldReadResult::ObjectRejected`).
         *          버전(`SerializeReadParams::versioned`): 루트 속성 `_schemaVersion` 이 기대한 판과 다르면 이관하지 않고 `VersionMismatch` 입니다.
         */
        static SerializeRead deserialize( void* pInstance, const TypeInfo& typeInfo, const XMLNode& element, const SerializeReadParams& params = {},
                                          const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        /**
         * @brief `PROPERTY( Required )` 칸 가운데 @p element 에 적히지 않은 것을 경로(`_listBone[2]._parentIndex`)로 모읍니다.
         * @details 적는 자리는 속성이거나 자식 요소다. 구조체 칸은 이름이 칸 이름인 자식 요소, 구조체 목록은 칸 이름의 자식 요소 안에 원소가 차례로 들어 있다.
         *          그 안으로 들어가 원소마다 본다 — 최상위만 보면 목록 원소 안의 빠진 칸이 초기값으로 읽힌다. @p prefix 는 경로 앞부분이다(최상위는 빈 값).
         *          소유 포인터 목록(GameObject 의 `_listComponent`)은 원소 태그 이름이 런타임 타입이라 그 타입의 칸으로 본다.
         */
        static void collectMissingRequired( const XMLNode& element, const TypeInfo& typeInfo, vector<string>& outListPath, const string& prefix = string() );

        /** @brief XML 을 절대 경로에 씁니다. 기본값과 같은 칸은 쓰지 않습니다(필수 칸은 씁니다). 옵션은 `serialize` 와 같습니다. */
        [[nodiscard]] static bool saveToFile( const AbsolutePath& absPath, const void* pInstance, const TypeInfo& typeInfo, const SerializeWriteParams& params = {},
                                              const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        // 에셋 id 로 읽는 입구는 `ReflectedXMLFile`(desc · 데이터 에셋) 한 곳이다. 여기 두면 데이터 에셋 검사와 실패 뒤 되돌리기를 건너뛴다.

    private:
        friend struct XMLSerializerTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 이름이 @p typeInfo 인 문서 루트를 찾습니다. 없으면 `Xml.WrongRoot` 를 남기고 무효 노드입니다(다른 종류의 파일을 조용히 읽지 않는다). */
        [[nodiscard]] static XMLNode findDocumentRoot( const XMLDocument& document, const TypeInfo& typeInfo );
    };
} // namespace sw
