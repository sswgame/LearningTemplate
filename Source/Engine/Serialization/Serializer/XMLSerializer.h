/**
 * @file XMLSerializer.h
 * @brief XML 백엔드 인터페이스와 TypeInfo 기반 XML 직렬화, 역직렬화입니다.
 * @note 리플렉션이 아닌 콘텐츠(테이블, 타일맵, 툴)는 Serialization/XML/XMLDocument 를 씁니다.
 */
#pragma once
#include "Core/Foundation/expected.h"

#include "Engine/Content/AssetID.h"
#include "Engine/EngineMinimal.h"
#include "Engine/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/StrictRead.h"

namespace sw
{
    struct TypeInfo;

    /** @brief `XMLDocumentBackend::getDeserializationRoot` 와 `IXMLBackend::getCurrentNode` 가 반환하는 노드입니다. */
    class XMLNode;
    class XMLDocument;

    /** @brief 자식 요소를 방문하는 콜백입니다. 불리는 동안 그 자식이 백엔드의 현재 노드가 됩니다. */
    using XMLChildVisitDelegate = Delegate<void( string_view tagName )>;

    /**
     * @class IXMLBackend
     * @brief XML 직렬화와 역직렬화를 맡는 백엔드 인터페이스입니다.
     */
    class SW_API IXMLBackend
    {
    public:
        /** @brief 가상 소멸자입니다. */
        virtual ~IXMLBackend()                           = default;
        IXMLBackend( const IXMLBackend& )                = default;
        IXMLBackend& operator=( const IXMLBackend& )     = default;
        IXMLBackend( IXMLBackend&& ) noexcept            = default;
        IXMLBackend& operator=( IXMLBackend&& ) noexcept = default;

        // ------------------------------------------------------------------------------
        // 1) 쓰기: 루트, 값과 속성, 자식 요소
        // ------------------------------------------------------------------------------
        /** @brief XML 직렬화를 시작합니다. */
        virtual void initializeXMLSerialization( const utf8* pRootTagName ) = 0;
        /** @brief 값을 XML 자식 요소로 씁니다. */
        virtual void writeValue( const utf8* pTagName, const utf8* pValueString ) = 0;
        /** @brief 값을 현재 부모 요소의 XML 속성(attribute)으로 씁니다. */
        virtual void writeAttribute( const utf8* pAttrName, const utf8* pValueString ) = 0;
        /** @brief 자식 요소를 열고 그 안으로 들어갑니다. 이후 쓰기는 그 요소에 붙습니다. */
        virtual void beginMap( const utf8* pTagName ) = 0;
        /** @brief beginMap 으로 연 요소를 닫고 부모로 돌아갑니다. */
        virtual void endMap() = 0;
        /** @brief 직렬화를 마무리하고 XML 문자열을 반환합니다. */
        virtual string endSerialize() = 0;

        // ------------------------------------------------------------------------------
        // 2) 읽기: 루트, 값과 속성, 자식 요소
        // ------------------------------------------------------------------------------
        /**
         * @brief XML 역직렬화를 시작합니다.
         * @note XML 을 `string_view` 로 받습니다. `const utf8*` 로 받으면 부르는 쪽이 `string_view::data()` 를 넘기며
         *       길이가 사라지고, 뷰가 더 큰 버퍼의 일부면 널 종단이 없어 파서가 끝을 넘어 읽습니다. `XMLDocument::parse` 도
         *       `string_view` 를 받아 `load_buffer(data, size)` 로 읽습니다.
         *       루트 이름이 @p pRootTagName 이 아니면 다른 종류의 파일이다 — `Xml.WrongRoot` 를 남기고 false 입니다(첫 루트로 대신 읽지 않는다).
         */
        [[nodiscard]] virtual bool initializeXMLDeserialization( string_view xmlStr, const utf8* pRootTagName ) = 0;
        /** @brief XML 자식 요소에서 값을 읽습니다. */
        [[nodiscard]] virtual bool readValue( const utf8* pTagName, string& outValue ) = 0;
        /** @brief 현재 부모 요소의 XML 속성을 읽습니다. */
        [[nodiscard]] virtual bool readAttribute( const utf8* pAttrName, string& outValue ) = 0;
        /** @brief 현재 부모의 자식 요소로 내려갑니다. 없으면 false 입니다. */
        virtual bool pushChild( const utf8* pTagName )
        {
            (void)pTagName;
            return false;
        }
        /** @brief 첫 자식 요소로 내려갑니다. 이름을 모를 때 씁니다. 없으면 false 입니다. */
        virtual bool pushFirstChild() { return false; }
        /** @brief pushChild 로 내려가기 전의 부모로 돌아갑니다. */
        virtual void popChild() {}

        // ------------------------------------------------------------------------------
        // 2-1) 노드 단위 접근: 임의 중첩 컨테이너용
        //      태그 이름에 의존하지 않고 자식을 순서대로 훑으려면 필요하다.
        // ------------------------------------------------------------------------------
        /** @brief 현재 노드의 텍스트를 설정합니다. */
        virtual void writeText( const utf8* pText ) { (void)pText; }
        /** @brief 현재 노드의 텍스트를 읽습니다. */
        [[nodiscard]] virtual bool readText( string& outText )
        {
            (void)outText;
            return false;
        }
        /** @brief 현재 노드(그 서브트리)를 XML 원문 문자열로 가져옵니다. 지원하지 않으면 false 입니다. 알 수 없는 원소를 그대로 보관할 때 씁니다. */
        [[nodiscard]] virtual bool readCurrentNodeXML( string& outXML )
        {
            (void)outXML;
            return false;
        }
        /** @brief XML 원문 원소 하나를 현재 부모의 자식으로 그대로 붙입니다. 보관해 둔 원소를 다시 쓸 때 씁니다. */
        virtual void writeRawElement( string_view xml ) { (void)xml; }
        /** @brief 현재 노드의 자식 요소를 이름과 상관없이 순서대로 방문합니다. */
        virtual bool iterateChildren( const XMLChildVisitDelegate& callback )
        {
            (void)callback;
            return false;
        }
        /**
         * @brief 읽는 중인 현재 노드입니다. 노드를 내줄 수 없는 백엔드는 무효 노드를 반환합니다.
         * @details 안쪽 원소의 모르는 속성과 자식을 orphan 으로 남길 때 쓴다. 무효 노드면 그 검사를 건너뛴다.
         */
        [[nodiscard]] virtual XMLNode getCurrentNode() const;

    protected:
        /** @brief 태그 · 속성 이름은 `XMLNode::isSameName` 하나로 찾는다(대소문자 무시). 키 정책 옵션은 없다. */
        IXMLBackend() noexcept = default;
    };
} // namespace sw

namespace sw
{
    /**
     * @class XMLDocumentBackend
     * @brief XMLDocument 를 쓰는 XML 백엔드입니다.
     */
    class SW_API XMLDocumentBackend : public IXMLBackend
    {
    public:
        /** @brief 빈 XMLDocument 백엔드를 만듭니다. */
        XMLDocumentBackend();
        /** @brief 구현을 정리합니다. */
        virtual ~XMLDocumentBackend() override;

        /** @brief XML 직렬화를 시작합니다. */
        void initializeXMLSerialization( const utf8* pRootTagName ) override;
        /** @brief 값을 XML 자식 요소로 씁니다. */
        void writeValue( const utf8* pTagName, const utf8* pValueString ) override;
        /** @brief 값을 현재 부모 요소의 XML 속성으로 씁니다. */
        void writeAttribute( const utf8* pAttrName, const utf8* pValueString ) override;
        /** @brief 자식 요소를 열고 그 안으로 들어갑니다. */
        void beginMap( const utf8* pTagName ) override;
        /** @brief beginMap 으로 연 요소를 닫고 부모로 돌아갑니다. */
        void endMap() override;
        /** @brief 직렬화를 마무리하고 XML 문자열을 반환합니다. */
        string endSerialize() override;

        /** @brief XML 역직렬화를 시작합니다. */
        [[nodiscard]] bool initializeXMLDeserialization( string_view xmlStr, const utf8* pRootTagName ) override;
        /** @brief 부르는 쪽이 이미 찾은 요소를 읽기 시작합니다(이름을 보지 않는다). @p element 의 문서가 읽는 동안 살아 있어야 합니다. 무효 노드면 false 입니다. */
        [[nodiscard]] bool initializeFromElement( const XMLNode& element );
        /** @brief XML 자식 요소에서 값을 읽습니다. */
        [[nodiscard]] bool readValue( const utf8* pTagName, string& outValue ) override;
        /** @brief 현재 부모 요소의 XML 속성을 읽습니다. */
        [[nodiscard]] bool readAttribute( const utf8* pAttrName, string& outValue ) override;
        /** @brief 현재 부모의 자식 요소로 내려갑니다. 없으면 false 입니다. */
        bool pushChild( const utf8* pTagName ) override;
        /** @brief 첫 자식 요소로 내려갑니다. */
        bool pushFirstChild() override;
        /** @brief pushChild 로 내려가기 전의 부모로 돌아갑니다. */
        void popChild() override;
        /** @brief 현재 노드의 텍스트를 설정합니다. */
        void writeText( const utf8* pText ) override;
        /** @brief 현재 노드(그 서브트리)를 XML 원문으로 씁니다. */
        [[nodiscard]] bool readCurrentNodeXML( string& outXML ) override;
        /** @brief XML 원문 원소 하나를 현재 부모의 자식으로 붙입니다. 원문을 읽지 못하면 아무것도 붙이지 않습니다. */
        void writeRawElement( string_view xml ) override;
        /** @brief 현재 노드의 텍스트를 읽습니다. */
        [[nodiscard]] bool readText( string& outText ) override;
        /** @brief 현재 노드의 자식 요소를 순서대로 방문합니다. */
        bool iterateChildren( const XMLChildVisitDelegate& callback ) override;
        /** @brief 읽는 중인 현재 노드입니다. 이 백엔드가 살아 있는 동안만 유효합니다. */
        [[nodiscard]] XMLNode getCurrentNode() const override;

        /**
         * @brief 역직렬화 중인 문서의 루트 노드입니다. 초기화 전이면 무효 노드입니다.
         * @details `XMLSerializer::deserializeSoft` 가 이 노드로 버전 속성과 orphan 자식을 훑는다. 같은 문자열을 두 번
         *          파싱하지 않게 하려는 것이다(형제 `JSONSerializer::deserializeSoft` 도 문서 하나로 세 가지를 모두 처리한다).
         * @warning 반환된 노드는 이 백엔드가 살아 있는 동안만 유효합니다(문서를 이 백엔드가 소유합니다).
         */
        XMLNode getDeserializationRoot() const;

    private:
        struct Impl;
        unique_ptr<Impl> _impl;
    };
} // namespace sw

namespace sw
{
    /**
     * @class XMLSerializer
     * @brief TypeInfo 리플렉션으로 XML 을 쓰고 읽습니다.
     */
    class SW_API XMLSerializer
    {
    public:
        // ------------------------------------------------------------------------------
        // 4) 백엔드를 지정하는 경우와 기본 XMLDocumentBackend 를 쓰는 경우
        // ------------------------------------------------------------------------------
        /** @brief 지정한 백엔드로 객체를 XML 로 직렬화합니다. */
        static string serialize( const void* pInstance, const TypeInfo& typeInfo,
                                 IXMLBackend&            backend,
                                 const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        /** @brief 지정한 백엔드로 XML 에서 객체를 역직렬화합니다. */
        [[nodiscard]] static bool deserialize( void* pInstance, const TypeInfo& typeInfo,
                                               IXMLBackend& backend, string_view xmlStr,
                                               const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /** @brief 기본 XMLDocumentBackend 로 객체를 XML 로 직렬화합니다. */
        static string serialize( const void* pInstance, const TypeInfo& typeInfo,
                                 const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        /**
         * @brief 기본 XMLDocumentBackend 로 XML 에서 객체를 엄격하게 역직렬화합니다. 모르는 칸, 읽지 못한 칸, 범위 밖 값, 빠진 필수 칸(`PROPERTY( Required )`)은 실패입니다.
         * @details `readStrict` 의 결과를 타입 이름으로 알린다(`StrictRead::report`). 층을 겹쳐 읽는 쪽(설정)은 `deserializeSoft` 로 읽고 다 겹친 뒤에 본다.
         */
        [[nodiscard]] static bool deserialize( void* pInstance, const TypeInfo& typeInfo, string_view xmlStr,
                                               const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        /**
         * @brief 문서 루트(이름이 @p typeInfo)를 엄격하게 읽습니다. 모르는 칸 · 읽지 못한 값 · 범위 밖 값 · 빠진 필수 칸을 모두 결과에 담고 로그는 남기지 않습니다.
         * @details 알리는 일은 부르는 쪽이 결과로 한다(`StrictRead::report` · `describe`). `deserialize` 는 이것에 `report` 를 붙인 것이다.
         */
        [[nodiscard]] static StrictRead readStrict( void* pInstance, const TypeInfo& typeInfo, string_view xmlStr,
                                                    const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        /** @brief 부르는 쪽이 고른 요소 하나를 엄격하게 읽습니다. 요소의 이름은 보지 않습니다(`deserializeElementSoft` 와 같은 자리). */
        [[nodiscard]] static StrictRead readStrictElement( void* pInstance, const TypeInfo& typeInfo, const XMLNode& element,
                                                           const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        /** @brief 이름이 @p typeInfo 인 문서 루트를 찾습니다. 없으면 `Xml.WrongRoot` 를 남기고 무효 노드입니다(다른 종류의 파일을 조용히 읽지 않는다). */
        [[nodiscard]] static XMLNode findDocumentRoot( const XMLDocument& document, const TypeInfo& typeInfo );
        /**
         * @brief `PROPERTY( Required )` 칸 가운데 @p element 에 적히지 않은 것을 경로(`_listBone[2]._parentIndex`)로 모읍니다.
         * @details 적는 자리는 속성이거나 자식 요소다. 구조체 칸은 이름이 칸 이름인 자식 요소, 구조체 목록은 칸 이름의 자식 요소 안에 원소가 차례로 들어 있다.
         *          그 안으로 들어가 원소마다 본다 — 최상위만 보면 목록 원소 안의 빠진 칸이 초기값으로 읽힌다. @p prefix 는 경로 앞부분이다(최상위는 빈 값).
         *          소유 포인터 목록(GameObject 의 `_listComponent`)은 원소 태그 이름이 런타임 타입이라 그 타입의 칸으로 본다.
         */
        static void collectMissingRequired( const XMLNode& element, const TypeInfo& typeInfo, vector<string>& outListPath, const string& prefix = string() );

        /** @brief XML 을 절대 경로에 씁니다. */
        [[nodiscard]] static bool saveToFile( const AbsolutePath& absPath, const void* pInstance, const TypeInfo& typeInfo,
                                              const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );
        /** @brief 절대 경로나 에셋 경로에서 XML 을 읽어 엄격하게 역직렬화합니다(`deserialize` 와 같은 규칙). */
        [[nodiscard]] static bool loadFromAsset( const AssetID& assetID, void* pInstance, const TypeInfo& typeInfo,
                                                 const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        // ------------------------------------------------------------------------------
        // 5) Soft 역직렬화와 버전: orphan 수집, 루트 _schemaVersion
        // ------------------------------------------------------------------------------
        /**
         * @brief Soft 역직렬화입니다. 변환하지 못한 필드를 orphan 으로 모읍니다.
         * @return 문서를 읽지 못하거나 루트 이름이 타입 이름이 아니면(`Xml.WrongRoot`) `NotParsed`, 읽지 못한 칸이나 범위 밖 값이 있으면 `Rejected`(루트의 orphan 과 범위는 끝까지 본다)입니다(`SoftReadResult`).
         *         orphan 목록이 있으면 읽지 못한 필드는 orphan 으로 넘어가고 읽기 전 값으로 남습니다(`ObjectReadSession`, 컨테이너는 칸 원문 하나가 orphan 이다).
         *         되돌릴 수 없으면(읽다 만 소유 포인터 목록) 그 뒤를 읽지 않고 `Rejected` 입니다. 안쪽(구조체 칸, 컨테이너 원소인 구조체 · 컴포넌트)의
         *         금지된 필드도 그 칸을 넘기지 않고 `Rejected` 입니다(`FieldReadResult::ObjectRejected`).
         */
        [[nodiscard]] static SoftReadResult deserializeSoft( void* pInstance, const TypeInfo& typeInfo, string_view xmlStr,
                                                             vector<SchemaOrphanValue>* pOutListOrphan = nullptr, uint32* pOutVersion = nullptr,
                                                             const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /**
         * @brief 부르는 쪽이 고른 요소 하나를 Soft 로 읽습니다. 요소의 이름은 보지 않습니다 — 한 파일 안의 요소 하나를 소유하는 타입(`PackEngineSettings` 의 `<Engine>`)의 길입니다.
         * @return 무효 노드면 `NotParsed`, 그 밖은 `deserializeSoft` 와 같습니다.
         */
        [[nodiscard]] static SoftReadResult deserializeElementSoft( void* pInstance, const TypeInfo& typeInfo, const XMLNode& element,
                                                                    vector<SchemaOrphanValue>* pOutListOrphan = nullptr, uint32* pOutVersion = nullptr,
                                                                    const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /** @brief 루트 속성 `_schemaVersion` 을 붙여 XML 로 직렬화합니다. 문서를 글로 쓰지 못하면 그 까닭입니다(빈 글을 실패로 돌려주지 않는다 — JSON 과 같은 계약). */
        [[nodiscard]] static expected<string> serializeVersioned( uint32 version, const void* pInstance, const TypeInfo& typeInfo,
                                                                  const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /** @brief 이미 열린 부모 요소에 `_schemaVersion` 과 PROPERTY 를 씁니다. 스칼라는 속성으로 씁니다. */
        static void serializeVersionedInto( IXMLBackend& backend, uint32 version, const void* pInstance, const TypeInfo& typeInfo,
                                            const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring ) );

        /** @brief 버전을 읽고 soft 역직렬화합니다. 판이 @p currentVersion 과 다르면 이관하지 않고 false 입니다(정확 일치). 읽은 판은 돌려주지 않는다(성공이면 @p currentVersion). */
        [[nodiscard]] static bool deserializeVersioned( void* pInstance, const TypeInfo& typeInfo, string_view xmlStr,
                                                        uint32                  currentVersion = 0,
                                                        const SerializeContext& context        = SerializeContext::getDefault( SerializePurpose::Authoring ) );
    };

} // namespace sw
