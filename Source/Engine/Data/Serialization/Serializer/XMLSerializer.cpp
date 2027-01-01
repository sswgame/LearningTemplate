#include "pch.h"

#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/ObjectReadSession.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeReadParams.h"
#include "Engine/Data/Serialization/Serializer/StrictReadResult.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/ReflectedInstance.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    // 스크립트가 쓰는 키와 같은지 여기서 본다. 헤더가 생성 상수를 바로 쓰면 스크립트 표를 고칠 때마다 직렬화를 보는 모든 파일이 다시 컴파일된다.
    static_assert( string_view{ kSchemaVersionKey } == SchemaKey::kSchemaVersion, "Config/Dev/ScriptReadKeys.json 의 _schemaVersion 과 kSchemaVersionKey 가 다르다" );

    namespace
    {
        /** @brief 맵 항목(`kXMLEntryTag`)의 키 속성입니다(`<entry key="a">`). */
        constexpr const utf8* kXMLKeyAttribute = "key";

        /** @brief 자식 요소를 방문하는 콜백입니다. 불리는 동안 그 자식이 백엔드의 현재 노드가 됩니다. */
        using XMLChildVisitDelegate = Delegate<void( string_view tagName )>;

        /**
         * @class XMLDocumentBackend
         * @brief XMLDocument 하나와 지금 읽고 쓰는 노드의 스택을 듭니다. `XMLSerializer` 만 씁니다.
         */
        class XMLDocumentBackend
        {
        public:
            /** @brief 타입 이름을 태그 이름으로 바꿉니다(`::` 는 태그에 쓸 수 없어 `__`). 쓰기와 읽기가 같은 이름을 보게 한다. */
            static string sanitizeTag( const utf8* pName )
            {
                string s( pName != nullptr ? pName : "" );
                for ( size_t position = 0; ( position = s.find( "::", position ) ) != string::npos; position += 2 )
                {
                    s.replace( position, 2, "__" );
                }
                return s;
            }

            /** @brief XML 직렬화를 시작합니다. */
            void beginSerialize( const utf8* pRootTagName )
            {
                _doc.clear();
                const string  tag  = sanitizeTag( pRootTagName );
                const XMLNode root = _doc.appendRoot( tag.c_str() );
                _currentParent     = root;
                _listNodeStack.push_back( root );
            }

            /** @brief 값을 XML 자식 요소로 씁니다. */
            void writeValue( const utf8* pTagName, const utf8* pValueString )
            {
                if ( _currentParent.isValid() == false )
                    return;

                const string tag  = sanitizeTag( pTagName );
                XMLNode      node = _currentParent.appendChild( tag.c_str() );
                if ( StringUtil::isNullOrEmpty( pValueString ) == false )
                    node.setValue( pValueString );
            }

            /** @brief 값을 현재 부모 요소의 XML 속성으로 씁니다. */
            void writeAttribute( const utf8* pAttributeName, const utf8* pValueString )
            {
                if ( _currentParent.isValid() == false )
                    return;

                const string name = sanitizeTag( pAttributeName );
                _currentParent.setAttribute( name.c_str(), pValueString != nullptr ? pValueString : "" );
            }

            /** @brief 자식 요소를 열고 그 안으로 들어갑니다. */
            void beginMap( const utf8* pTagName )
            {
                if ( _currentParent.isValid() == false )
                    return;

                const string  tag  = sanitizeTag( pTagName );
                const XMLNode node = _currentParent.appendChild( tag.c_str() );
                _listNodeStack.push_back( node );
                _currentParent = node;
            }

            /** @brief beginMap 으로 연 요소를 닫고 부모로 돌아갑니다. */
            void endMap() { popChild(); }

            /** @brief 직렬화를 마무리하고 XML 문자열을 반환합니다. */
            string endSerialize() { return _doc.saveToString(); }

            /** @brief 부르는 쪽이 이미 찾은 요소를 읽기 시작합니다(이름을 보지 않는다). @p element 의 문서가 읽는 동안 살아 있어야 합니다. 무효 노드면 false 입니다. */
            [[nodiscard]] bool beginReadFromElement( const XMLNode& element )
            {
                _listNodeStack.clear();
                _currentParent = element;
                if ( element.isValid() == false )
                    return false;
                _listNodeStack.push_back( element );
                return true;
            }

            /** @brief 현재 부모 요소의 XML 속성을 읽습니다. */
            [[nodiscard]] bool readAttribute( const utf8* pAttributeName, string& outValue )
            {
                if ( _currentParent.isValid() == false )
                    return false;

                const string name   = sanitizeTag( pAttributeName );
                const utf8*  pValue = _currentParent.findAttribute( name.c_str() );
                if ( pValue == nullptr )
                    return false;

                outValue = pValue;
                return true;
            }

            /** @brief 현재 부모의 자식 요소로 내려갑니다. 없으면 false 입니다. */
            bool pushChild( const utf8* pTagName )
            {
                if ( _currentParent.isValid() == false )
                    return false;

                const string  tag   = sanitizeTag( pTagName );
                const XMLNode child = _currentParent.findChild( tag.c_str() );
                if ( child.isValid() == false )
                    return false;

                _listNodeStack.push_back( child );
                _currentParent = child;
                return true;
            }

            /** @brief 첫 자식 요소로 내려갑니다. */
            bool pushFirstChild()
            {
                if ( _currentParent.isValid() == false )
                    return false;
                const XMLNode child = _currentParent.findChild( nullptr );
                if ( child.isValid() == false )
                    return false;
                _listNodeStack.push_back( child );
                _currentParent = child;
                return true;
            }

            /** @brief pushChild 로 내려가기 전의 부모로 돌아갑니다. */
            void popChild()
            {
                if ( _listNodeStack.size() <= 1 )
                    return;
                _listNodeStack.pop_back();
                _currentParent = _listNodeStack.back();
            }

            /** @brief 현재 노드의 텍스트를 설정합니다. */
            void writeText( const utf8* pText )
            {
                if ( _currentParent.isValid() && pText != nullptr )
                    _currentParent.setValue( pText );
            }

            /** @brief 현재 노드의 텍스트를 읽습니다. */
            [[nodiscard]] bool readText( string& outText )
            {
                if ( _currentParent.isValid() == false )
                    return false;
                const utf8* pText = _currentParent.getText();
                outText           = ( pText != nullptr ) ? pText : "";
                return true;
            }

            /** @brief 현재 노드(그 서브트리)를 XML 원문으로 씁니다. */
            [[nodiscard]] bool readCurrentNodeXML( string& outXML )
            {
                if ( _currentParent.isValid() == false )
                    return false;
                outXML = _currentParent.toString();
                return outXML.empty() == false;
            }

            /** @brief XML 원문 원소 하나를 현재 부모의 자식으로 붙입니다. 원문을 읽지 못하면 아무것도 붙이지 않습니다. */
            void writeRawElement( string_view xml )
            {
                if ( _currentParent.isValid() == false || xml.empty() )
                    return;
                XMLDocument rawDoc;
                if ( rawDoc.parse( xml, "<kept element>" ) == false )
                    return;
                const XMLNode rawRoot = rawDoc.getRoot();
                if ( rawRoot.isValid() )
                    (void)_currentParent.appendClone( rawRoot );
            }

            /** @brief 현재 노드의 자식 요소를 순서대로 방문합니다. */
            bool forEachChild( const XMLChildVisitDelegate& callback )
            {
                if ( _currentParent.isValid() == false || callback.isBound() == false )
                    return false;

                const XMLNode parent = _currentParent;
                bool          bAny{ false };
                for ( const XMLNode child : parent.children( nullptr ) )
                {
                    // 콜백이 도는 동안 그 자식이 현재 노드가 되어야 재귀 순회가 가능하다.
                    _listNodeStack.push_back( child );
                    _currentParent = child;

                    const utf8* pName = child.getName();
                    callback( string_view( pName != nullptr ? pName : "" ) );
                    bAny = true;

                    _listNodeStack.pop_back();
                    _currentParent = parent;
                }
                return bAny;
            }

            /** @brief 읽는 중인 현재 노드입니다. 이 백엔드가 살아 있는 동안만 유효합니다. */
            [[nodiscard]] XMLNode getCurrentNode() const { return _currentParent; }

            /** @brief 읽기를 시작한 요소(스택의 바닥)입니다. 초기화 전이면 무효 노드입니다. */
            [[nodiscard]] XMLNode getDeserializationRoot() const { return _listNodeStack.empty() ? XMLNode{} : _listNodeStack.front(); }

        private:
            XMLDocument     _doc;
            XMLNode         _currentParent;
            vector<XMLNode> _listNodeStack;
        };

        /**
         * @class XMLDefaultSamples
         * @brief 기본값과 같은 칸을 뺄 때(`SerializeWriteParams::withoutDefaults`) 견줄 기본 인스턴스입니다. 형식마다 하나를 만들어 되쓴다(목록 원소마다 다시 짓지 않는다).
         * @details 빼지 않는 쓰기와 기본 생성자가 없는 형식은 견줄 것이 없어 빈 주소다 — 그때 모든 칸을 쓴다. 언리얼 CDO 자리다.
         */
        class XMLDefaultSamples
        {
        public:
            explicit XMLDefaultSamples( const bool bOmitDefaults )
                : _bOmitDefaults{ bOmitDefaults ? SW_TRUE : SW_FALSE }
            {
            }

            [[nodiscard]] ObjectAddress getOrCreate( const TypeInfo& typeInfo )
            {
                if ( _bOmitDefaults == SW_FALSE || typeInfo.canConstruct() == false )
                    return ObjectAddress{ nullptr };
                auto sampleIt = _mapTypeToSample.find( &typeInfo );
                if ( sampleIt == _mapTypeToSample.end() )
                    sampleIt = _mapTypeToSample.emplace( &typeInfo, ReflectedInstance::create( typeInfo ) ).first;
                return ObjectAddress{ sampleIt->second.get() };
            }

        private:
            unordered_map<const TypeInfo*, ReflectedInstance> _mapTypeToSample{};
            uint8                                             _bOmitDefaults : 1;
        };

        struct XMLSerializerInternal
        {
            /**
             * @brief 이름이 @p pRootTagName 인 루트를 찾습니다. 없으면 `Xml.WrongRoot` 를 남기고 무효 노드입니다.
             * @details 이름이 다른 루트는 다른 종류의 파일이다. 첫 루트로 대신 읽으면 칸이 모두 선택인 타입에서 빈 값으로 조용히 통과한다
             *          (언리얼 · Godot 도 에셋의 타입 표시가 다르면 읽지 않는다 — 기억에 따른 비교). 한 파일 안의 요소 하나를 읽는 쪽은 `deserialize` 의 요소 판으로 노드를 넘긴다.
             */
            [[nodiscard]] static XMLNode findNamedRoot( const XMLDocument& document, const utf8* pRootTagName )
            {
                const string  tag  = XMLDocumentBackend::sanitizeTag( pRootTagName );
                const XMLNode root = document.getRoot( tag.c_str() );
                if ( root.isValid() )
                    return root;
                const XMLNode firstRoot = document.getRoot();
                SW_LOG_ERROR_ID( "Xml.WrongRoot", "XML document has root <%#> where <%#> is required - it is another kind of file", firstRoot.isValid() ? firstRoot.getName() : "", tag.c_str() );
                return XMLNode{};
            }

            /**
             * @brief 프로퍼티 이름, 안 되면 별칭 순으로 `tryName( pName )` 을 불러 처음 성공하면 true 입니다.
             * @details 자식 요소 들어가기(컨테이너 · 중첩 구조체)와 속성 읽기가 이 "이름 → 별칭" 루프 하나를 씁니다.
             */
            template <typename TryNameFunc>
            [[nodiscard]] static bool tryNameOrAlias( const PropertyInfo& prop, TryNameFunc&& tryName )
            {
                if ( tryName( prop._name.c_str() ) )
                    return true;
                return ContainerUtil::containsIf( prop._listAlias, [&tryName]( const hashed_string& alias )
                { return alias.empty() == false && tryName( alias.c_str() ); } );
            }

            /** @brief 컨테이너를 지금 노드 "안에" 적습니다 — 시퀀스 원소는 구조체면 타입 이름 태그, 그 외에는 `<item>`, 맵 항목은 `<entry key="K">` 입니다. */
            class ContainerWriter final : public ContainerVisitor::IWriter
            {
            public:
                ContainerWriter( XMLDocumentBackend& backend, const SerializeContext& context, XMLDefaultSamples& samples, const NestedContainerInfo& shape )
                    : _backend{ backend }
                    , _context{ context }
                    , _samples{ samples }
                    , _shape{ shape }
                {
                }

                void beginSequence( size_t ) override {}
                void endSequence() override {}
                void beginMap( size_t ) override {}
                void endMap() override {}

                void beginMapEntry( const ValueAddress key, const hashed_string& keyTypeName ) override
                {
                    StringBuilder<constant::buffer::kMax8192> keyText;
                    ValueSerializer::valueToText( keyText, key, keyTypeName, _context, _shape.findBinding( keyTypeName ) );
                    _backend.beginMap( kXMLEntryTag );
                    _backend.writeAttribute( kXMLKeyAttribute, keyText.c_str() );
                }

                void endMapEntry() override { _backend.endMap(); }

                // 시퀀스 원소인 컨테이너는 `<item>` 안에, 맵 값인 컨테이너는 `<entry>` 안에 바로 적는다.
                void beginNestedContainer( const ContainerSlot slot ) override
                {
                    if ( slot == ContainerSlot::SequenceElement )
                        _backend.beginMap( kXMLItemTag );
                }

                void endNestedContainer( const ContainerSlot slot ) override
                {
                    if ( slot == ContainerSlot::SequenceElement )
                        _backend.endMap();
                }

                void writeOwnedPointer( const ObjectAddress object ) override
                {
                    const void* const pObject = object.get();
                    if ( pObject == nullptr )
                        return;
                    // 맡아 둔 원소(모르는 타입)는 읽은 원문 그대로 다시 쓴다.
                    SerializeContext::OpaqueElementView opaque{};
                    if ( _context.tryGetOpaqueElement( pObject, opaque ) && opaque._format == SerializeFormat::XML )
                    {
                        _backend.writeRawElement( opaque._text );
                        return;
                    }
                    // 다형 원소만 태그 이름이 곧 런타임 타입 정보다.
                    const TypeInfo* pRuntimeType = _context.findRuntimeTypeInfo( pObject );
                    if ( pRuntimeType == nullptr )
                        return;
                    _backend.beginMap( pRuntimeType->_name.c_str() );
                    writeXMLProperties( object, _samples.getOrCreate( *pRuntimeType ), *pRuntimeType, _backend, _context, _samples );
                    _backend.endMap();
                }

                void writeValueObject( const ValueAddress value, const hashed_string&, const TypeInfo& typeInfo, ContainerSlot ) override
                {
                    _backend.beginMap( typeInfo._name.c_str() );
                    // 값 구조체 원소의 값 주소는 그 구조체 타입의 객체 주소다.
                    writeXMLProperties( ObjectAddress{ value.get() }, _samples.getOrCreate( typeInfo ), typeInfo, _backend, _context, _samples );
                    _backend.endMap();
                }

                void writeScalar( const ValueAddress value, const hashed_string& typeName, const ContainerSlot slot ) override
                {
                    StringBuilder<constant::buffer::kMax8192> text;
                    ValueSerializer::valueToText( text, value, typeName, _context, _shape.findBinding( typeName ) );
                    if ( slot == ContainerSlot::SequenceElement )
                        _backend.writeValue( kXMLItemTag, text.c_str() );
                    else
                        _backend.writeText( text.c_str() );
                }

            private:
                XMLDocumentBackend&     _backend;
                const SerializeContext& _context;
                XMLDefaultSamples&      _samples; ///< 구조체 원소가 견줄 기본 인스턴스
                NestedContainerInfo     _shape;   ///< 맨 바깥 단계의 원소 · 키 묶음(`findBinding`)
            };

            /** @brief 지금 노드 "안의" 컨테이너를 읽습니다 — 자식 태그 이름에 기대지 않고 차례로 훑습니다(다형 원소만 이름 = 타입). */
            class ContainerReader final : public ContainerVisitor::IReader
            {
            public:
                ContainerReader( XMLDocumentBackend& backend, const SerializeContext& context, const ObjectReadSession& ownerSession, vector<RestoredPropertyValue>* pOutListRestored,
                                 const PropertyInfo& propForOrphan )
                    : _backend{ backend }
                    , _context{ context }
                    , _ownerSession{ ownerSession }
                    , _pOutListRestored{ pOutListRestored }
                    , _propForOrphan{ propForOrphan }
                    , _currentTagName{}
                    , _shape{ propForOrphan._container }
                {
                }

                // 원소 수는 미리 세지 않는다 — 자식을 차례로 훑는다. 빈 컨테이너도 Read 다.
                ContainerReadResult beginSequence( size_t& outCountHint ) override
                {
                    outCountHint = 0;
                    return ContainerReadResult::Read;
                }

                ContainerReadResult beginMap( size_t& outCountHint ) override
                {
                    outCountHint = 0;
                    return ContainerReadResult::Read;
                }

                ContainerReadResult forEachElement( const ContainerElementVisitDelegate& visit ) override
                {
                    ContainerReadResult total{ ContainerReadResult::Read };
                    size_t              elementIndex{ 0 };
                    // 자식이 없으면 false 다 — 빈 컨테이너라 볼 것이 없다.
                    (void)_backend.forEachChild( SW_DELEGATE_LAMBDA( XMLChildVisitDelegate, [&]( string_view tagName )
                    {
                        if ( ContainerVisitor::shouldStopReading( total ) )
                            return;
                        _currentTagName = tagName;
                        total           = ContainerVisitor::mergeResult( total, visit( elementIndex++ ) );
                    } ) );
                    return total;
                }

                ContainerReadResult readMapKey( const MutableValueAddress key, const hashed_string& keyTypeName ) override
                {
                    string keyText;
                    (void)_backend.readAttribute( kXMLKeyAttribute, keyText ); // 없으면 빈 키 — 아래 파싱이 거른다
                    return readText( key, keyTypeName, keyText );
                }

                ContainerReadResult readOwnedPointer() override
                {
                    // 태그 이름이 런타임 타입이다.
                    const TypeInfo* pType   = nullptr;
                    void* const     pObject = _context.createOwnedPointer( _currentTagName, pType );
                    if ( pObject == nullptr )
                    {
                        // 모르는(만들 수 없는) 타입이다 — 원문을 맡긴다(다음 저장이 그대로 다시 쓴다). 맡을 곳이 없으면 건너뛴다.
                        string rawXML;
                        if ( _backend.readCurrentNodeXML( rawXML ) )
                        {
                            SerializeContext::OpaqueElementView opaque{};
                            opaque._typeName = _currentTagName;
                            opaque._format   = SerializeFormat::XML;
                            opaque._text     = rawXML;
                            (void)_context.keepOpaqueElement( opaque ); // 맡지 못하면 건너뛴다
                        }
                        return ContainerReadResult::Read;
                    }
                    // 원소 안의 못 읽은 칸 — orphan 목록이 있으면 거기 남고 Read, 엄격 읽기면 FieldFailed 다. 금지된 필드는 ObjectRejected 로 올라간다.
                    return ContainerVisitor::toElementResult( readNestedXMLIntoInstance( MutableObjectAddress{ pObject }, *pType, _backend, _context, _ownerSession.getOrphanList(), _pOutListRestored ) );
                }

                ContainerReadResult readValueObject( const MutableValueAddress value, const hashed_string&, const TypeInfo& typeInfo, const ContainerSlot slot ) override
                {
                    // 값 구조체 원소의 값 주소는 그 구조체 타입의 객체 주소다.
                    const MutableObjectAddress element{ value.get() };
                    if ( slot == ContainerSlot::SequenceElement )
                        return ContainerVisitor::toElementResult( readNestedXMLIntoInstance( element, typeInfo, _backend, _context, _ownerSession.getOrphanList(), _pOutListRestored ) );
                    // 맵 값의 구조체는 `<entry>` 안의 `<TypeName>` 자식이다. 자식이 없으면 기본값 그대로 넣는다.
                    if ( _backend.pushFirstChild() == false )
                        return ContainerReadResult::Read;
                    const FieldReadResult entryResult = readNestedXMLIntoInstance( element, typeInfo, _backend, _context, _ownerSession.getOrphanList(), _pOutListRestored );
                    _backend.popChild();
                    return ContainerVisitor::toElementResult( entryResult );
                }

                // 시퀀스 원소는 `<item>` 의 글, 맵 값은 `<entry>` 의 글이다 — 둘 다 지금 노드의 글이다.
                ContainerReadResult readScalar( const MutableValueAddress value, const hashed_string& typeName, ContainerSlot ) override
                {
                    string text;
                    (void)_backend.readText( text ); // 없으면 빈 글 — 아래 파싱이 실패로 알린다
                    return readText( value, typeName, text );
                }

                ContainerReadResult skipElement( const size_t elementIndex ) override
                {
                    SW_LOG_WARNING_ID( "Serialization.ElementDropped", "'%#' has more elements than it can hold - element %# dropped", _propForOrphan._name.c_str(), elementIndex );
                    string droppedText;
                    (void)_backend.readText( droppedText ); // 구조체 원소면 비어 있다 — 실패로 알리는 것이 목적이다
                    if ( _ownerSession.keepOrphan( SchemaOrphanValue::makeUnreadableText( _propForOrphan, _context, std::move( droppedText ) ) ) == false )
                        return ContainerReadResult::ObjectRejected;
                    return ContainerReadResult::FieldFailed;
                }

            private:
                /** @brief 글 하나를 값으로 읽습니다. 못 읽으면 그 글을 orphan 으로 남기고 FieldFailed 입니다(조용히 버리지 않는다). */
                ContainerReadResult readText( const MutableValueAddress value, const hashed_string& typeName, const string& text ) const
                {
                    if ( SchemaReadUtil::parseTextValueCoerced( value, typeName, _shape.findBinding( typeName ), text, _context ) )
                        return ContainerReadResult::Read;
                    if ( _ownerSession.keepOrphan( SchemaOrphanValue::makeUnreadableText( _propForOrphan, _context, text ) ) == false )
                        return ContainerReadResult::ObjectRejected;
                    return ContainerReadResult::FieldFailed;
                }

            private:
                XMLDocumentBackend&            _backend;
                const SerializeContext&        _context;
                const ObjectReadSession&       _ownerSession;     ///< 컨테이너 칸을 가진 객체의 세션(orphan 을 모을 곳)
                vector<RestoredPropertyValue>* _pOutListRestored; ///< 소프트 읽기가 되돌린 칸(모든 깊이) — 루트의 범위 검사가 뺀다. 엄격 읽기는 nullptr
                const PropertyInfo&            _propForOrphan;
                string_view                    _currentTagName;
                NestedContainerInfo            _shape; ///< 맨 바깥 단계의 원소 · 키 묶음(`findBinding`)
            };

            /**
             * @brief 객체의 칸을 지금 노드에 씁니다. 구조체 칸은 그 값 주소를 안쪽 타입의 객체 주소로 적어 다시 부릅니다.
             * @details @p defaults 와 값이 같은 칸은 쓰지 않는다(없는 칸의 읽기가 그 값이다). 구조체 칸은 그 칸의 기본값, 컨테이너 · optional 의 구조체 원소는 그 형식의 기본값과 견준다 — 읽기가 원소를 만드는 값이다.
             */
            static void writeXMLProperties( const ObjectAddress instance, const ObjectAddress defaults, const TypeInfo& typeInfo, XMLDocumentBackend& backend,
                                            const SerializeContext& context, XMLDefaultSamples& samples )
            {
                const void* const pInstance = instance.get();
                // 칸 차례(기반부터)는 걷기 한 곳이 정한다 — 쓰기 · 읽기 · 문서가 같은 차례를 본다(`ReflectPropertyVisitor`).
                const ReflectPropertyVisitor propertyVisitor{ context.getTypeRegistry(), ReflectVisitParams{} };
                (void)propertyVisitor.visitProperties( typeInfo, pInstance, [&]( const ReflectVisitConstField& field )
                {
                    const PropertyInfo& prop = field._property;
                    if ( PropertySerializer::shouldSerializeProperty( typeInfo, prop, context ) == false )
                        return ReflectVisitFlow::Continue;

                    const ValueAddress          propValue{ field._pValue }; // 걷기가 이미 구한 값 주소다
                    const PropertyFieldCategory category = PropertySerializer::classifyProperty( prop );
                    // 없는 optional 칸은 기본값이 아니라 빈 값으로 읽힌다 — 값이 있으면 기본값과 같아도 쓴다.
                    const bool bCanOmit = defaults.get() != nullptr && category != PropertyFieldCategory::Optional && PropertySerializer::isAlwaysWritten( prop ) == false;
                    if ( bCanOmit && PropertySerializer::isPropertyValueEqual( prop, instance, defaults, context ) )
                        return ReflectVisitFlow::Continue;
                    if ( category == PropertyFieldCategory::Container )
                    {
                        // 프로퍼티 이름이 곧 컨테이너 요소다. 그 안에 원소들이 들어간다.
                        backend.beginMap( prop._name.c_str() );
                        const NestedContainerInfo& shape = prop._container;
                        ContainerWriter            writer( backend, context, samples, shape );
                        ContainerVisitor::write( propValue, shape, writer, context );
                        backend.endMap();
                        return ReflectVisitFlow::Continue;
                    }
                    // 빈 optional 은 쓰지 않는다(읽기가 없는 속성 · 원소를 빈 값으로 받는다).
                    if ( PropertySerializer::isOptionalEmpty( prop, instance ) )
                        return ReflectVisitFlow::Continue;
                    if ( const TypeInfo* const pNestedType = findElementStruct( prop, category, context ) )
                    {
                        const bool          bOptional      = category == PropertyFieldCategory::Optional;
                        const void* const   pStruct        = bOptional ? PropertySerializer::findOptional( prop )->getElementConst( propValue.get(), 0 ) : propValue.get();
                        const ObjectAddress structDefaults = bOptional || defaults.get() == nullptr ? samples.getOrCreate( *pNestedType ) : ObjectAddress{ prop.getRawPointer( defaults.get() ) };
                        backend.beginMap( prop._name.c_str() );
                        writeXMLProperties( ObjectAddress{ pStruct }, structDefaults, *pNestedType, backend, context, samples );
                        backend.endMap();
                        return ReflectVisitFlow::Continue;
                    }
                    // 그 밖의 칸은 속성 하나다. 갈래마다의 글은 `formatPropertyText` 가 정한다.
                    backend.writeAttribute( prop._name.c_str(), PropertySerializer::formatPropertyText( prop, instance, context ).c_str() );
                    return ReflectVisitFlow::Continue;
                } );
            }

            /** @brief 칸이 자식 원소 하나로 적히는 구조체(구조체 칸, 구조체를 담은 optional 칸)이면 그 형식입니다. 아니면 nullptr 입니다. 쓰기 · 읽기 · 자리 검사가 이 판정 하나를 쓴다. */
            [[nodiscard]] static const TypeInfo* findElementStruct( const PropertyInfo& prop, const PropertyFieldCategory category, const SerializeContext& context )
            {
                if ( category == PropertyFieldCategory::Optional )
                    return ValueSerializer::findNestedObjectType( prop._container._elementTypeName, prop.findElementBinding(), context );
                return category == PropertyFieldCategory::Value ? ValueSerializer::findNestedObjectType( prop._typeName, prop.findValueBinding(), context ) : nullptr;
            }

            /** @brief 칸이 원소로 적히면(컨테이너 · 중첩 구조체) true, 속성으로 적히면 false 입니다. */
            static bool isElementProperty( const PropertyInfo& prop, const SerializeContext& context )
            {
                const PropertyFieldCategory category = PropertySerializer::classifyProperty( prop );
                return category == PropertyFieldCategory::Container || findElementStruct( prop, category, context ) != nullptr;
            }

            /**
             * @brief 안쪽 원소(컴포넌트 · 구조체 칸 · 컨테이너의 구조체 원소)를 읽고, orphan 목록이 있으면 그 원소의 모르는 속성 · 자식도 orphan 으로 남깁니다.
             * @details 루트 원소는 `readCurrentElementSoft` 가 따로 훑는다. 안쪽 원소의 모르는 이름은 타입 이름을 붙여 적는다(`SpriteComponent.<모르는 이름>`) —
             *          로드가 끝난 뒤 `SchemaReadUtil::finishVersionedRead` 이 루트 타입 이름과 함께 경고한다.
             */
            [[nodiscard]] static FieldReadResult readNestedXMLIntoInstance( const MutableObjectAddress instance, const TypeInfo& typeInfo, XMLDocumentBackend& backend, const SerializeContext& context,
                                                                            vector<SchemaOrphanValue>* pOutListOrphan, vector<RestoredPropertyValue>* pOutListRestored )
            {
                const FieldReadResult propertiesResult = readXMLIntoInstance( instance, typeInfo, backend, context, pOutListOrphan, pOutListRestored );
                if ( appendUnknownXMLChildOrphans( backend.getCurrentNode(), typeInfo, context, pOutListOrphan, typeInfo._name.c_str() ) == false )
                    return FieldReadResult::ObjectRejected;
                return propertiesResult;
            }

            /**
             * @brief 소프트 읽기가 읽기 전 값으로 되돌린 컨테이너 칸의 원문 전체를 orphan 하나로 남깁니다. 지금 노드는 그 칸의 원소입니다.
             * @details 되돌리면 읽힌 원소도 버려지므로 실패한 원소만 적은 orphan(원소 읽기가 남긴 것)은 버린 값을 다 말하지 못한다. 그래서 이 칸을 읽는 동안
             *          쌓인 orphan 을 지우고 칸 원문 하나로 바꾼다(바이너리 · JSON 이 칸 페이로드 하나를 orphan 으로 남기는 것과 같다).
             * @return 칸 원문을 읽지 못하거나 orphan 상한(`ObjectReadSession::appendOrphan`)을 넘으면 오류를 남기고 false 입니다. 세션이 객체째 실패로 표시한다.
             */
            [[nodiscard]] static bool keepContainerFieldOrphan( const PropertyInfo& prop, const SerializeContext& context, XMLDocumentBackend& backend, size_t orphanCountBefore,
                                                                vector<SchemaOrphanValue>& outListOrphan )
            {
                string fieldXML;
                if ( backend.readCurrentNodeXML( fieldXML ) == false )
                {
                    SW_LOG_ERROR_ID( "Serialization.OrphanUnkeepable", "'%#' could not be read and its source text cannot be kept as an orphan - the object is not read", prop._name.c_str() );
                    return false;
                }
                outListOrphan.erase( outListOrphan.begin() + static_cast<ptrdiff_t>( orphanCountBefore ), outListOrphan.end() );
                return ObjectReadSession::appendOrphan( outListOrphan, SchemaOrphanValue::makeUnreadableText( prop, context, std::move( fieldXML ) ) );
            }

            /**
             * @brief `readXMLIntoInstance` 가 필드마다 나눠 쓰는 읽기 상태입니다. 칸 결과 처리 · 되돌리기는 세션(`ObjectReadSession`)이 하고, 여기는 XML 의 토큰 읽기(속성 · 자식 원소)만 든다.
             * @details 소프트 읽기(orphan 목록이 있음)는 읽지 못한 필드를 orphan 으로 넘기고 이어 읽는다. 그 필드는 읽기 전 값이다(바이너리 · JSON 과 같다).
             *          구조체 칸은 안쪽 세션이 같은 규칙으로 안쪽 필드만 되돌리므로, 칸 자신은 담지 않는다.
             *          되돌릴 수 없으면(소유 포인터 목록, 코덱 결함) 그 뒤를 읽지 않고 객체째 실패한다(`ObjectReadSession::isRejected`).
             */
            struct XMLReadState
            {
                ObjectReadSession              _session;
                MutableObjectAddress           _instance;
                XMLDocumentBackend&            _backend;
                const SerializeContext&        _context;
                vector<RestoredPropertyValue>* _pOutListRestored; ///< 되돌린 칸을 모을 곳(모든 깊이가 같은 목록) — 엄격 읽기는 nullptr

                /** @brief 프로퍼티 이름 요소 안에 든 컨테이너 필드를 읽습니다. 요소가 없으면 기본값을 채웁니다. */
                void readContainerProperty( const PropertyInfo& prop )
                {
                    void* const pInstance    = _instance.get();
                    void* const pPropPointer = prop.getRawPointer( pInstance );
                    const bool  bEntered     = tryNameOrAlias( prop, [&]( const utf8* pName )
                    {
                        return _backend.pushChild( pName );
                    } );
                    if ( bEntered == false )
                    {
                        PropertySerializer::applyPropertyDefault( prop, MutableObjectAddress{ pInstance } );
                        return;
                    }
                    if ( _session.beginField( prop ) )
                    {
                        vector<SchemaOrphanValue>* const pOutListOrphan    = _session.getOrphanList();
                        const size_t                     orphanCountBefore = pOutListOrphan != nullptr ? pOutListOrphan->size() : 0;
                        ContainerReader                  reader( _backend, _context, _session, _pOutListRestored, prop );
                        // 원소 안의 금지된 필드 · 되돌리지 못한 필드(ObjectRejected)는 칸을 되돌려 orphan 으로 넘기지 않고 객체째 실패한다.
                        _session.finishField( ContainerVisitor::toFieldResult( ContainerVisitor::read( MutableValueAddress{ pPropPointer }, prop._container, reader, _context ) ), [&]
                        {
                            // 모을 곳이 없는 세션은 orphan 을 버린다(`ObjectReadSession::keepOrphan` 과 같은 규칙).
                            return pOutListOrphan == nullptr || keepContainerFieldOrphan( prop, _context, _backend, orphanCountBefore, *pOutListOrphan );
                        } );
                    }
                    _backend.popChild();
                }

                /** @brief 중첩 구조체 필드(구조체를 담은 optional 포함)를 읽습니다. 요소가 없으면 기본값(optional 은 빈 값)을 채웁니다. */
                void readNestedProperty( const PropertyInfo& prop, const TypeInfo& nestedType )
                {
                    void* const pInstance    = _instance.get();
                    void*       pPropPointer = prop.getRawPointer( pInstance );
                    const bool  bEntered     = tryNameOrAlias( prop, [&]( const utf8* pName )
                    {
                        return _backend.pushChild( pName );
                    } );
                    if ( bEntered == false )
                    {
                        PropertySerializer::applyPropertyDefault( prop, MutableObjectAddress{ pInstance } );
                        return;
                    }
                    if ( const ISequenceContainerWrapper* const pOptional = PropertySerializer::findOptional( prop ) )
                    {
                        pOptional->clear( pPropPointer );
                        pOptional->addDefaultElement( pPropPointer );
                        pPropPointer = pOptional->getElement( pPropPointer, 0 );
                    }
                    // 소프트 읽기의 안쪽 실패는 안쪽 필드가 이미 되돌렸으므로 FieldFailed 는 엄격 읽기에서만 온다.
                    _session.finishNestedField( readNestedXMLIntoInstance( MutableObjectAddress{ pPropPointer }, nestedType, _backend, _context, _session.getOrphanList(), _pOutListRestored ) );
                    _backend.popChild();
                }

                /** @brief 속성 하나로 적힌 스칼라 필드를 읽습니다. 속성이 없으면 기본값을 채웁니다. */
                void readScalarProperty( const PropertyInfo& prop )
                {
                    void* const pInstance    = _instance.get();
                    void* const pPropPointer = prop.getRawPointer( pInstance );
                    string      stringValue;
                    const bool  bReadOk = tryNameOrAlias( prop, [&]( const utf8* pName )
                    {
                        return _backend.readAttribute( pName, stringValue );
                    } );
                    if ( bReadOk == false )
                    {
                        PropertySerializer::applyPropertyDefault( prop, MutableObjectAddress{ pInstance } );
                        return;
                    }
                    if ( _session.beginField( prop ) == false )
                        return;
                    // 비트필드는 그 비트만 쓴다. 불리언이 아닌 글("ture")은 false 로 삼키지 않고 실패로 남긴다.
                    // 비트필드 · 시간 길이 칸(칸의 `Units` 로 읽는다) · optional 칸(원소 하나)은 칸째 읽기를 탄다.
                    const bool bWholeField = PropertySerializer::classifyProperty( prop ) != PropertyFieldCategory::Value;
                    const bool bApplied    = bWholeField ? PropertySerializer::applyPropertyText( prop, MutableObjectAddress{ pInstance }, stringValue, _context )
                                                         : SchemaReadUtil::parseTextValueCoerced( MutableValueAddress{ pPropPointer }, prop._typeName, prop.findValueBinding(), stringValue, _context );
                    _session.finishField( bApplied ? FieldReadResult::Read : FieldReadResult::FieldFailed, [&]
                    { return _session.keepOrphan( SchemaOrphanValue::makeUnreadableText( prop, _context, stringValue ) ); } );
                }
            };

            /**
             * @brief 지금 원소에서 @p typeInfo 의 필드를 읽습니다.
             * @return 금지된 필드가 있거나 되돌리지 못하면 ObjectRejected, 엄격 읽기(orphan 목록 없음)에서 읽지 못한 필드가 있으면 FieldFailed 입니다.
             *         소프트 읽기는 읽지 못한 필드를 orphan 으로 넘기고 Read 입니다.
             */
            [[nodiscard]] static FieldReadResult readXMLIntoInstance( const MutableObjectAddress instance, const TypeInfo& typeInfo, XMLDocumentBackend& backend, const SerializeContext& context,
                                                                      vector<SchemaOrphanValue>* pOutListOrphan, vector<RestoredPropertyValue>* pOutListRestored )
            {
                XMLReadState state{
                    ObjectReadSession{ instance, typeInfo, context, pOutListOrphan, pOutListOrphan != nullptr },
                    instance, backend, context, pOutListRestored
                };

                // 쓰기(`writeXMLProperties`)와 같은 걷기다. 되돌리지 못한 칸이 나오면 남은 칸은 읽지 않는다.
                const ReflectPropertyVisitor propertyVisitor{ context.getTypeRegistry(), ReflectVisitParams{} };
                (void)propertyVisitor.visitProperties( typeInfo, instance.get(), [&]( const ReflectVisitField& field )
                {
                    const PropertyInfo& prop = field._property;
                    // 이 목적이 다루지 않는 필드는 지금 값 그대로다(기본값을 채우지 않는다). 저작 파일의 런타임 상태는 로드 오류다.
                    if ( PropertySerializer::shouldSerializeProperty( typeInfo, prop, context ) == false )
                    {
                        if ( PropertySerializer::isForbiddenInFile( prop, context ) && hasXMLField( backend, prop ) )
                            state._session.rejectForbidden( prop );
                        return ReflectVisitFlow::Continue;
                    }
                    // 원소로 적힌 칸(`isElementProperty`)만 따로 읽고, 나머지는 속성 하나다(없는 optional 은 빈 값 — `applyPropertyDefault`).
                    const PropertyFieldCategory category    = PropertySerializer::classifyProperty( prop );
                    const TypeInfo* const       pNestedType = findElementStruct( prop, category, context );
                    if ( category == PropertyFieldCategory::Container )
                        state.readContainerProperty( prop );
                    else if ( pNestedType != nullptr )
                        state.readNestedProperty( prop, *pNestedType );
                    else
                        state.readScalarProperty( prop );
                    return state._session.isRejected() ? ReflectVisitFlow::Stop : ReflectVisitFlow::Continue;
                } );

                // 이 깊이에서 되돌린 칸을 루트의 목록에 더한다 — 범위 검사는 루트에서 한 번, 모든 깊이를 본다.
                const vector<RestoredPropertyValue>& listRestored = state._session.getRestoredValues();
                if ( pOutListRestored != nullptr )
                    pOutListRestored->insert( pOutListRestored->end(), listRestored.begin(), listRestored.end() );
                return state._session.finish();
            }

            /** @brief 지금 원소에 프로퍼티 @p prop 의 속성이나 자식(지금 이름 또는 옛 이름)이 있으면 true 입니다. 읽는 위치는 그대로입니다. */
            static bool hasXMLField( XMLDocumentBackend& backend, const PropertyInfo& prop )
            {
                string     ignoredText;
                const bool bAttribute = tryNameOrAlias( prop, [&]( const utf8* pName )
                {
                    return backend.readAttribute( pName, ignoredText );
                } );
                if ( bAttribute )
                    return true;
                return tryNameOrAlias( prop, [&]( const utf8* pName )
                {
                    if ( backend.pushChild( pName ) == false )
                        return false;
                    backend.popChild();
                    return true;
                } );
            }

            /** @brief 파일에 적힌 모르는 이름 하나를 orphan 으로 남깁니다. @p pOwnerTypeName 이 있으면 경고에 찍을 이름 앞에 붙입니다. orphan 상한을 넘으면 false 입니다. */
            [[nodiscard]] static bool appendUnknownNameOrphan( const utf8* pWrittenName, const utf8* pText, const utf8* pOwnerTypeName,
                                                               vector<SchemaOrphanValue>& outListOrphan )
            {
                return ObjectReadSession::appendOrphan( outListOrphan, SchemaOrphanValue::makeUnknownName( string_view{ pWrittenName }, pOwnerTypeName, pText != nullptr ? pText : "" ) );
            }

            /**
             * @brief 원소 @p node 의 속성 · 자식 가운데 읽기가 보지 않는 것을 orphan 으로 남깁니다 — 타입이 모르는 이름, 되풀이된 자식, 자리가 틀린 칸(속성이어야 할 값을 원소로, 또는 거꾸로).
             * @details 칸은 자리(`isElementProperty`)마다 첫 것만 읽는다. 남기지 않으면 적은 값이 알림 없이 사라지고 칸은 초기값이 된다 — 속성의 되풀이는 파싱이 거절한다(`XMLDocument`).
             * @param pOwnerTypeName 안쪽 원소면 그 타입 이름(경고에 붙는다), 루트면 nullptr 입니다.
             * @return orphan 상한을 넘으면 false 입니다(모을 곳이 없으면 아무것도 하지 않고 true).
             */
            [[nodiscard]] static bool appendUnknownXMLChildOrphans( XMLNode node, const TypeInfo& typeInfo, const SerializeContext& context,
                                                                    vector<SchemaOrphanValue>* pOutListOrphan, const utf8* pOwnerTypeName = nullptr )
            {
                if ( pOutListOrphan == nullptr || node.isValid() == false )
                    return true;

                // 이름은 대소문자를 무시해 맞춘다(`XMLNode::isSameName`) — 대소문자만 다른 태그 · 속성은 그 칸으로 읽혔고 경고가 남았다.
                for ( const XMLNode child : node.children( nullptr ) )
                {
                    const utf8* pChildName = child.getName();
                    if ( pChildName == nullptr )
                        continue;
                    if ( XMLNode::isSameName( pChildName, kSchemaVersionKey ) )
                        continue;
                    const PropertyInfo* pChildProperty = typeInfo.findPropertyByNameText( pChildName );
                    if ( pChildProperty != nullptr && isElementProperty( *pChildProperty, context ) )
                    {
                        const XMLNode repeated = child.findNextSibling( pChildName );
                        if ( repeated.isValid() && appendUnknownNameOrphan( pChildName, repeated.getText(), pOwnerTypeName, *pOutListOrphan ) == false )
                            return false;
                        continue;
                    }
                    if ( appendUnknownNameOrphan( pChildName, child.getText(), pOwnerTypeName, *pOutListOrphan ) == false )
                        return false;
                }

                for ( XMLNode::Attribute attr = node.getFirstAttribute(); attr.isValid(); attr = attr.getNext() )
                {
                    const utf8* pAttributeName = attr.getName();
                    if ( pAttributeName == nullptr )
                        continue;
                    if ( XMLNode::isSameName( pAttributeName, kSchemaVersionKey ) )
                        continue;
                    const PropertyInfo* pAttributeProperty = typeInfo.findPropertyByNameText( pAttributeName );
                    if ( pAttributeProperty != nullptr && isElementProperty( *pAttributeProperty, context ) == false )
                        continue;
                    if ( appendUnknownNameOrphan( pAttributeName, attr.getValue(), pOwnerTypeName, *pOutListOrphan ) == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief 백엔드가 가리키는 요소(문서 루트 또는 부르는 쪽이 고른 요소)를 소프트로 읽습니다. 버전 속성 · 값 · orphan 자식을 노드 하나로 다 합니다.
             * @details 씬 · 프리팹 로드가 씬 오브젝트마다 이 길로 간다 — 같은 글을 두 번 파싱하지 않는다(형제 `JSONSerializer::deserialize` 도 문서 하나만 쓴다).
             */
            [[nodiscard]] static SerializeReadResult readCurrentElementSoft( XMLDocumentBackend& backend, void* pInstance, const TypeInfo& typeInfo,
                                                                             vector<SchemaOrphanValue>* pOutListOrphan, uint32* pOutVersion, const SerializeContext& context )
            {
                const XMLNode root = backend.getDeserializationRoot();
                if ( root.isValid() == false )
                    return SerializeReadResult::NotParsed;

                if ( pOutVersion != nullptr )
                {
                    *pOutVersion     = 0;
                    const utf8* pVer = root.findAttribute( kSchemaVersionKey );
                    if ( pVer != nullptr )
                    {
                        uint64 ver{ 0 };
                        // 읽지 못한 판을 0 으로 보면 옛 판 이주가 엉뚱한 문서에 돈다 — 거절한다.
                        if ( StringUtil::parseUint64( pVer, ver, StringUtil::kDecimalBase ) == false || ver > MathUtil::kMaxUInt32 )
                        {
                            SW_LOG_ERROR_ID( "Serialization.SchemaVersionUnreadable", "_schemaVersion '%#' of %# is not a 32-bit unsigned number - the document is not read", pVer,
                                             typeInfo._name.c_str() );
                            return SerializeReadResult::Rejected;
                        }
                        *pOutVersion = static_cast<uint32>( ver );
                    }
                }

                // 칸 하나를 읽지 못해도 멈추지 않는다 — 루트의 모르는 자식과 범위 밖 값까지 모아야 부르는 쪽이 한 번에 다 알린다.
                vector<RestoredPropertyValue> listRestored;
                const bool                    bPropertiesRead = readXMLIntoInstance( MutableObjectAddress{ pInstance }, typeInfo, backend, context, pOutListOrphan, &listRestored ) == FieldReadResult::Read;

                if ( appendUnknownXMLChildOrphans( root, typeInfo, context, pOutListOrphan ) == false )
                    return SerializeReadResult::Rejected;

                // 선언된 범위는 읽기 공통 끝에서 본다(바이너리 · JSON 과 같다). 되돌린 칸은 파일 값이 아니라 뺀다.
                const bool bWithinRange = PropertyConstraints::isReadAccepted( typeInfo, ObjectAddress{ pInstance }, listRestored );
                return bPropertiesRead && bWithinRange ? SerializeReadResult::Read : SerializeReadResult::Rejected;
            }

            /** @brief 부르는 쪽이 고른 요소 하나를 소프트로 읽습니다. 무효 노드면 `NotParsed` 입니다. @p element 의 문서가 읽는 동안 살아 있어야 합니다. */
            [[nodiscard]] static SerializeReadResult readElementSoft( const XMLNode& element, void* pInstance, const TypeInfo& typeInfo, vector<SchemaOrphanValue>* pOutListOrphan,
                                                                      uint32* pOutVersion, const SerializeContext& context )
            {
                XMLDocumentBackend backend;
                if ( backend.beginReadFromElement( element ) == false )
                    return SerializeReadResult::NotParsed;
                return readCurrentElementSoft( backend, pInstance, typeInfo, pOutListOrphan, pOutVersion, context );
            }
        };

        /** @brief 필수 칸 걷기(`PropertyConstraints::collectSourceErrorsIn`)가 읽는 XML 원문입니다. 스칼라는 속성, 구조체 · 목록은 칸 이름의 자식 원소다. */
        struct XMLRequiredSource
        {
            static bool tryGetField( const XMLNode& element, const PropertyInfo& prop, XMLNode& outChild, string& outText, bool& outbText )
            {
                outChild                     = element.findChild( prop._name.c_str() );
                const utf8* const pAttribute = element.findAttribute( prop._name.c_str() );
                outbText                     = pAttribute != nullptr;
                outText                      = outbText ? string( pAttribute ) : string();
                return outbText || outChild.isValid();
            }
            static bool hasBody( const XMLNode& child ) { return child.isValid(); }
            static bool isObject( const XMLNode& child ) { return child.isValid(); }
            static void collectKeys( const XMLNode& child, vector<string>& outListKey )
            {
                for ( const XMLNode entry : child.children() )
                {
                    const utf8* const pKey = entry.findAttribute( kXMLKeyAttribute );
                    if ( pKey != nullptr )
                        outListKey.emplace_back( pKey );
                }
            }
            /** @brief 소유 포인터 목록(컴포넌트 목록)은 태그 이름이 런타임 타입이다(`readOwnedPointer` 와 같은 규칙). */
            template <typename TVisit>
            static void forEachElement( const XMLNode& child, const PropertyInfo& /*prop*/, const TVisit& visit )
            {
                size_t elementIndex{ 0 };
                for ( const XMLNode item : child.children() )
                {
                    const utf8* const pTagName = item.getName();
                    visit( elementIndex++, item, StringUtil::isNullOrEmpty( pTagName ) ? nullptr : PropertyConstraints::findWrittenType( pTagName ) );
                }
            }
        };
    } // namespace

    string XMLSerializer::serialize( const void* pInstance, const TypeInfo& typeInfo, const SerializeWriteParams& params, const SerializeContext& context )
    {
        if ( params.getUnknown() != nullptr )
        {
            SW_LOG_ERROR_ID( "XMLSerializer.KeptUnknownNotWritable", "%#: kept unknown fields are written only by BinarySerializer - the object is not written", typeInfo._name.c_str() );
            return {};
        }
        XMLDocumentBackend backend;
        backend.beginSerialize( typeInfo._name.c_str() );
        if ( params.hasVersionHeader() )
        {
            const string verString = to_string( params.getVersion() );
            backend.writeAttribute( kSchemaVersionKey, verString.c_str() );
        }
        XMLDefaultSamples samples{ params.shouldOmitDefaults() };
        XMLSerializerInternal::writeXMLProperties( ObjectAddress{ pInstance }, samples.getOrCreate( typeInfo ), typeInfo, backend, context, samples );
        return backend.endSerialize();
    }

    SerializeRead XMLSerializer::deserialize( void* pInstance, const TypeInfo& typeInfo, string_view xmlString, const SerializeReadParams& params, const SerializeContext& context )
    {
        // 무효 루트(구문 오류 · 다른 이름)도 요소 판으로 넘긴다. 엄격 읽기는 거기서 어느 글인지를 더해 알린다(`Serialization.NotRead`).
        XMLDocument   document;
        const XMLNode root = xmlString.empty() || document.parse( xmlString ) == false ? XMLNode{} : findDocumentRoot( document, typeInfo );
        return deserialize( pInstance, typeInfo, root, params, context );
    }

    SerializeRead XMLSerializer::deserialize( void* pInstance, const TypeInfo& typeInfo, const XMLNode& element, const SerializeReadParams& params,
                                              const SerializeContext& context )
    {
        if ( params.hasVersionHeader() )
        {
            // 절차는 세 형식이 공통이다(`SchemaReadUtil::runPayloadVersionedRead`). 판은 루트 속성 `_schemaVersion` 이다.
            return SchemaReadUtil::runPayloadVersionedRead( MutableObjectAddress{ pInstance }, typeInfo, params,
                                                            SW_DELEGATE_LAMBDA( PayloadSoftReadFunction,
                                                                                [&]( const MutableObjectAddress target, const TypeInfo& targetType, vector<SchemaOrphanValue>& listOrphan, uint32& outVersion )
            {
                return XMLSerializerInternal::readElementSoft( element, target.get(), targetType, &listOrphan, &outVersion, context );
            } ) );
        }
        if ( params.getStrictness() == ReadStrictness::Soft )
            return { XMLSerializerInternal::readElementSoft( element, pInstance, typeInfo, params.getOrphanOutput(), nullptr, context ), 0 };

        vector<SchemaOrphanValue> listOrphan;
        const SerializeReadResult result = XMLSerializerInternal::readElementSoft( element, pInstance, typeInfo, &listOrphan, nullptr, context );
        // 필수 칸은 초기값으로 대신하지 않고, 겹친 열쇠는 받지 않는다(구조체 칸 · 목록 원소 안까지).
        SourceContractErrors sourceErrors;
        if ( result != SerializeReadResult::NotParsed )
            collectSourceErrors( element, typeInfo, sourceErrors );
        return { StrictReadResult( typeInfo, result, std::move( listOrphan ), std::move( sourceErrors ) ).reportResult( params.getSourceName() ), 0 };
    }

    XMLNode XMLSerializer::findDocumentRoot( const XMLDocument& document, const TypeInfo& typeInfo )
    {
        return XMLSerializerInternal::findNamedRoot( document, typeInfo._name.c_str() );
    }

    void XMLSerializer::collectSourceErrors( const XMLNode& element, const TypeInfo& typeInfo, SourceContractErrors& outErrors, const string& prefix )
    {
        PropertyConstraints::collectSourceErrorsIn<XMLRequiredSource>( element, typeInfo, outErrors, prefix );
    }

    bool XMLSerializer::saveToFile( const AbsolutePath& absPath, const void* pInstance, const TypeInfo& typeInfo, const SerializeWriteParams& params,
                                    const SerializeContext& context )
    {
        if ( absPath.empty() )
            return false;
        // 직렬화가 글을 못 만들면 빈 글이다 - 그대로 쓰면 있던 파일이 비워진다.
        const string completeText = serialize( pInstance, typeInfo, params, context );
        if ( completeText.empty() )
        {
            SW_LOG_ERROR_ID( "Serialization.EmptyOutput", "Serializing %# produced no XML - %# was not written", typeInfo._name.c_str(), absPath.c_str() );
            return false;
        }
        return AssetSaveUtil::saveText( absPath, AssetSaveUtil::SaveText::makeWithComplete( serialize( pInstance, typeInfo, params.withoutDefaults(), context ), completeText ) );
    }

} // namespace sw
