#include "pch.h"

#include "Engine/Serialization/Serializer/XMLSerializer.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Reflection/PropertyMetadata.h"
#include "Engine/Reflection/ReflectPropertyVisitor.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Serialization/Serializer/PropertyReadRollback.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw
{
    namespace
    {
        struct XMLSerializerInternal
        {
            /** @brief 타입 이름을 태그 이름으로 바꿉니다(`::` 는 태그에 쓸 수 없어 `__`). 쓰기와 읽기가 같은 이름을 보게 한다. */
            static string sanitizeTag( const utf8* pName )
            {
                string s( pName != nullptr ? pName : "" );
                for ( size_t pos = 0; ( pos = s.find( "::", pos ) ) != string::npos; pos += 2 )
                {
                    s.replace( pos, 2, "__" );
                }
                return s;
            }

            /**
             * @brief 이름이 @p pRootTagName 인 루트를 찾습니다. 없으면 `Xml.WrongRoot` 를 남기고 무효 노드입니다.
             * @details 이름이 다른 루트는 다른 종류의 파일이다. 첫 루트로 대신 읽으면 칸이 모두 선택인 타입에서 빈 값으로 조용히 통과한다
             *          (언리얼 · Godot 도 에셋의 타입 표시가 다르면 읽지 않는다 — 기억에 따른 비교). 한 파일 안의 요소 하나를 읽는 쪽은 `deserializeElementSoft` 로 노드를 넘긴다.
             */
            [[nodiscard]] static XMLNode findNamedRoot( const XMLDocument& document, const utf8* pRootTagName )
            {
                const string  tag  = sanitizeTag( pRootTagName );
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
                for ( const hashed_string& alias : prop._listAlias )
                {
                    if ( alias.empty() == false && tryName( alias.c_str() ) )
                        return true;
                }
                return false;
            }

            /** @brief 읽지 못한 글을 그 칸의 orphan 으로 남깁니다(로드가 끝난 뒤 버린 값으로 알린다). orphan 목록이 없으면 아무것도 하지 않습니다. */
            static void recordDroppedText( vector<SchemaOrphanValue>* pOutListOrphan, const PropertyInfo& prop, string_view text )
            {
                if ( pOutListOrphan == nullptr )
                    return;
                SchemaOrphanValue orphan;
                orphan._name         = prop._name;
                orphan._nameHash     = prop.getNameHash();
                orphan._wireTypeHash = 0;
                orphan._text         = string( text );
                pOutListOrphan->push_back( std::move( orphan ) );
            }

            /** @brief 컨테이너를 지금 노드 "안에" 적습니다 — 시퀀스 원소는 구조체면 타입 이름 태그, 그 외에는 `<item>`, 맵 항목은 `<entry key="K">` 입니다. */
            class ContainerWriter final : public IContainerWriter
            {
            public:
                ContainerWriter( IXMLBackend& backend, const SerializeContext& context, const NestedContainerInfo& shape )
                    : _backend{ backend }
                    , _context{ context }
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
                    ValueSerializer::valueToText( keyText, key, keyTypeName, _shape.findBinding( keyTypeName ), _context );
                    _backend.beginMap( kXMLEntryTag );
                    _backend.writeAttribute( kXMLKeyAttr, keyText.c_str() );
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
                    if ( _context.queryOpaqueElement( pObject, opaque ) && opaque._format == SerializeContext::OpaqueFormat::XML )
                    {
                        _backend.writeRawElement( opaque._text );
                        return;
                    }
                    // 다형 원소만 태그 이름이 곧 런타임 타입 정보다.
                    const TypeInfo* pRuntimeType = _context.getRuntimeTypeInfo( pObject );
                    if ( pRuntimeType == nullptr )
                        return;
                    _backend.beginMap( pRuntimeType->_name.c_str() );
                    writeXMLProperties( object, *pRuntimeType, _backend, _context );
                    _backend.endMap();
                }

                void writeValueObject( const ValueAddress value, const hashed_string&, const TypeInfo& typeInfo, ContainerSlot ) override
                {
                    _backend.beginMap( typeInfo._name.c_str() );
                    // 값 구조체 원소의 값 주소는 그 구조체 타입의 객체 주소다.
                    writeXMLProperties( ObjectAddress{ value.get() }, typeInfo, _backend, _context );
                    _backend.endMap();
                }

                void writeScalar( const ValueAddress value, const hashed_string& typeName, const ContainerSlot slot ) override
                {
                    StringBuilder<constant::buffer::kMax8192> text;
                    ValueSerializer::valueToText( text, value, typeName, _shape.findBinding( typeName ), _context );
                    if ( slot == ContainerSlot::SequenceElement )
                        _backend.writeValue( kXMLItemTag, text.c_str() );
                    else
                        _backend.writeText( text.c_str() );
                }

            private:
                IXMLBackend&            _backend;
                const SerializeContext& _context;
                NestedContainerInfo     _shape; ///< 맨 바깥 단계의 원소 · 키 묶음(`findBinding`)
            };

            /** @brief 지금 노드 "안의" 컨테이너를 읽습니다 — 자식 태그 이름에 기대지 않고 차례로 훑습니다(다형 원소만 이름 = 타입). */
            class ContainerReader final : public IContainerReader
            {
            public:
                ContainerReader( IXMLBackend& backend, const SerializeContext& context, vector<SchemaOrphanValue>* pOutListOrphan, vector<RestoredPropertyValue>* pOutListRestored,
                                 const PropertyInfo& propForOrphan )
                    : _backend{ backend }
                    , _context{ context }
                    , _pOutListOrphan{ pOutListOrphan }
                    , _pOutListRestored{ pOutListRestored }
                    , _propForOrphan{ propForOrphan }
                    , _currentTagName{}
                    , _shape{ propForOrphan.getContainerShape() }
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
                    (void)_backend.iterateChildren( SW_DELEGATE_LAMBDA( XMLChildVisitDelegate, [&]( string_view tagName )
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
                    (void)_backend.readAttribute( kXMLKeyAttr, keyText ); // 없으면 빈 키 — 아래 파싱이 거른다
                    return readText( key, keyTypeName, keyText );
                }

                ContainerReadResult readOwnedPointer() override
                {
                    // 태그 이름이 런타임 타입이다. 파일의 이름을 전역 이름 표에 넣지 않는다(`findInterned`).
                    const hashed_string typeName = hashed_string::findInterned( _currentTagName );
                    const TypeInfo*     pType    = typeName.empty() ? nullptr : engine::getSubsystem<TypeRegistry>().findType( typeName );
                    void*               pObject  = ( pType != nullptr ) ? _context.createOwnedPointer( typeName ) : nullptr;
                    if ( pObject == nullptr )
                    {
                        // 모르는(만들 수 없는) 타입이다 — 원문을 맡긴다(다음 저장이 그대로 다시 쓴다). 맡을 곳이 없으면 건너뛴다.
                        string rawXML;
                        if ( _backend.readCurrentNodeXML( rawXML ) )
                        {
                            SerializeContext::OpaqueElementView opaque{};
                            opaque._typeName = _currentTagName;
                            opaque._format   = SerializeContext::OpaqueFormat::XML;
                            opaque._text     = rawXML;
                            (void)_context.keepOpaqueElement( opaque ); // 맡지 못하면 건너뛴다
                        }
                        return ContainerReadResult::Read;
                    }
                    // 원소 안의 못 읽은 칸 — orphan 목록이 있으면 거기 남고 Read, 엄격 읽기면 FieldFailed 다. 금지된 필드는 ObjectRejected 로 올라간다.
                    return ContainerVisitor::toElementResult( readNestedXMLIntoInstance( MutableObjectAddress{ pObject }, *pType, _backend, _context, _pOutListOrphan, _pOutListRestored ) );
                }

                ContainerReadResult readValueObject( const MutableValueAddress value, const hashed_string&, const TypeInfo& typeInfo, const ContainerSlot slot ) override
                {
                    // 값 구조체 원소의 값 주소는 그 구조체 타입의 객체 주소다.
                    const MutableObjectAddress element{ value.get() };
                    if ( slot == ContainerSlot::SequenceElement )
                        return ContainerVisitor::toElementResult( readNestedXMLIntoInstance( element, typeInfo, _backend, _context, _pOutListOrphan, _pOutListRestored ) );
                    // 맵 값의 구조체는 `<entry>` 안의 `<TypeName>` 자식이다. 자식이 없으면 기본값 그대로 넣는다.
                    if ( _backend.pushFirstChild() == false )
                        return ContainerReadResult::Read;
                    const FieldReadResult entryResult = readNestedXMLIntoInstance( element, typeInfo, _backend, _context, _pOutListOrphan, _pOutListRestored );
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
                    recordDroppedText( _pOutListOrphan, _propForOrphan, droppedText );
                    return ContainerReadResult::FieldFailed;
                }

            private:
                /** @brief 글 하나를 값으로 읽습니다. 못 읽으면 그 글을 orphan 으로 남기고 FieldFailed 입니다(조용히 버리지 않는다). */
                ContainerReadResult readText( const MutableValueAddress value, const hashed_string& typeName, const string& text ) const
                {
                    if ( parseTextValueCoerced( value, typeName, _shape.findBinding( typeName ), text, _context ) )
                        return ContainerReadResult::Read;
                    recordDroppedText( _pOutListOrphan, _propForOrphan, text );
                    return ContainerReadResult::FieldFailed;
                }

            private:
                IXMLBackend&                   _backend;
                const SerializeContext&        _context;
                vector<SchemaOrphanValue>*     _pOutListOrphan;
                vector<RestoredPropertyValue>* _pOutListRestored; ///< 소프트 읽기가 되돌린 칸(모든 깊이) — 루트의 범위 검사가 뺀다. 엄격 읽기는 nullptr
                const PropertyInfo&            _propForOrphan;
                string_view                    _currentTagName;
                NestedContainerInfo            _shape; ///< 맨 바깥 단계의 원소 · 키 묶음(`findBinding`)
            };

            // 주소는 프로퍼티를 가진 객체다. 구조체 칸은 그 값 주소를 안쪽 타입의 객체 주소로 적어 다시 부른다.
            static void writeXMLProperties( const ObjectAddress instance, const TypeInfo& typeInfo, IXMLBackend& backend,
                                            const SerializeContext& context )
            {
                const void* const pInstance = instance.get();
                // 칸 차례(기반부터)는 걷기 한 곳이 정한다 — 쓰기 · 읽기 · 문서가 같은 차례를 본다(`ReflectPropertyVisitor`).
                const ReflectPropertyVisitor propertyVisitor{ context.getTypeRegistry(), ReflectVisitOptions{} };
                (void)propertyVisitor.visitProperties( typeInfo, pInstance, [&]( const ReflectVisitConstField& field )
                {
                    const PropertyInfo& prop = field._property;
                    if ( PropertySerializer::shouldSerializeProperty( typeInfo, prop, context ) == false )
                        return ReflectVisitFlow::Continue;

                    if ( prop._bIsBitField == SW_TRUE )
                    {
                        const bool bVal = prop.getValue<bool>( pInstance );
                        backend.writeAttribute( prop._name.c_str(), bVal ? "true" : "false" );
                        return ReflectVisitFlow::Continue;
                    }

                    const ValueAddress propValue{ prop.getRawPtr( pInstance ) };

                    if ( prop._bIsContainer && prop.hasContainerWrapper() )
                    {
                        // 프로퍼티 이름이 곧 컨테이너 요소다. 그 안에 원소들이 들어간다.
                        if ( prop._metadata->_bSkipIfEmpty == SW_TRUE && context.shouldWriteEmptyValues() == false && prop._containerWrapper->getSize( propValue.get() ) == 0 )
                            return ReflectVisitFlow::Continue; // 글 칸과 같은 규칙 — 스키마가 생략을 허락한 빈 목록은 쓰지 않는다
                        backend.beginMap( prop._name.c_str() );
                        const NestedContainerInfo shape = prop.getContainerShape();
                        ContainerWriter           writer( backend, context, shape );
                        ContainerVisitor::write( propValue, shape, writer, context );
                        backend.endMap();
                    }
                    else
                    {
                        const TypeInfo* pNestedType = ValueSerializer::findNestedObjectType( prop._typeName, prop.findValueBinding(), context );
                        if ( pNestedType != nullptr )
                        {
                            backend.beginMap( prop._name.c_str() );
                            writeXMLProperties( ObjectAddress{ propValue.get() }, *pNestedType, backend, context );
                            backend.endMap();
                        }
                        else
                        {
                            StringBuilder<constant::buffer::kMax8192> ss;
                            ValueSerializer::valueToText( ss, propValue, prop._typeName, prop.findValueBinding(), context );

                            // 기본은 "모두 쓴다" 이다. 그래야 파일에 없음과 명시적으로 비어 있음이
                            // 구분된다. 생략해도 좋다고 스키마가 선언한 필드만 비었을 때 뺀다.
                            if ( prop._metadata->_bSkipIfEmpty == SW_TRUE && context.shouldWriteEmptyValues() == false && ss.size() == 0 )
                                return ReflectVisitFlow::Continue;

                            backend.writeAttribute( prop._name.c_str(), ss.c_str() );
                        }
                    }
                    return ReflectVisitFlow::Continue;
                } );
            }

            /**
             * @brief @p pName 이 타입(상속 포함)의 프로퍼티 이름 · 별칭과 철자 그대로 같으면 true 입니다(`PropertyInfo::matchesNameText`).
             * @details 대소문자만 다른 태그 · 속성은 모르는 이름(orphan)이다 — JSON 과 같다.
             */
            static bool isNameKnown( const TypeInfo& typeInfo, const utf8* pName )
            {
                return pName != nullptr && typeInfo.findPropertyByNameText( pName ) != nullptr;
            }

            /** @brief 칸이 원소로 적히면(컨테이너 · 중첩 구조체) true, 속성으로 적히면 false 입니다. 쓰기(`writeXMLProperties`) · 읽기(`readXMLIntoInstance`)가 고르는 순서와 같습니다. */
            static bool isElementProperty( const PropertyInfo& prop, const SerializeContext& context )
            {
                if ( prop._bIsBitField == SW_TRUE )
                    return false;
                if ( prop._bIsContainer && prop.hasContainerWrapper() )
                    return true;
                return ValueSerializer::findNestedObjectType( prop._typeName, prop.findValueBinding(), context ) != nullptr;
            }

            /**
             * @brief 안쪽 원소(컴포넌트 · 구조체 칸 · 컨테이너의 구조체 원소)를 읽고, orphan 목록이 있으면 그 원소의 모르는 속성 · 자식도 orphan 으로 남깁니다.
             * @details 루트 원소는 `deserializeSoft` 가 따로 훑는다. 안쪽 원소의 모르는 이름은 타입 이름을 붙여 적는다(`SpriteComponent._clipPth`) —
             *          로드가 끝난 뒤 `finishVersionedRead` 이 루트 타입 이름과 함께 경고한다.
             */
            [[nodiscard]] static FieldReadResult readNestedXMLIntoInstance( const MutableObjectAddress instance, const TypeInfo& typeInfo, IXMLBackend& backend, const SerializeContext& context,
                                                                            vector<SchemaOrphanValue>* pOutListOrphan, vector<RestoredPropertyValue>* pOutListRestored )
            {
                const FieldReadResult propertiesResult = readXMLIntoInstance( instance, typeInfo, backend, context, pOutListOrphan, pOutListRestored );
                if ( pOutListOrphan != nullptr )
                    appendUnknownXMLChildOrphans( backend.getCurrentNode(), typeInfo, context, pOutListOrphan, typeInfo._name.c_str() );
                return propertiesResult;
            }

            /**
             * @brief 소프트 읽기에서 읽지 못한 컨테이너 칸을 읽기 전 값으로 되돌리고, 칸 전체의 원문을 orphan 하나로 남깁니다. 지금 노드는 그 칸의 원소입니다.
             * @details 되돌리면 읽힌 원소도 버려지므로 실패한 원소만 적은 orphan(원소 읽기가 남긴 것)은 버린 값을 다 말하지 못한다. 그래서 이 칸을 읽는 동안
             *          쌓인 orphan 을 지우고 칸 원문 하나로 바꾼다(바이너리 · JSON 이 칸 페이로드 하나를 orphan 으로 남기는 것과 같다).
             * @return 되돌리지 못하거나(소유 포인터 목록, 코덱 결함) 칸 원문을 읽지 못하면 오류를 남기고 false 입니다. 부른 쪽은 객체째 실패한다.
             */
            [[nodiscard]] static bool restoreContainerField( PropertyReadRollback& rollback, const PropertyInfo& prop, const MutableObjectAddress instance, IXMLBackend& backend,
                                                             const SerializeContext& context, size_t orphanCountBefore, vector<SchemaOrphanValue>& outListOrphan )
            {
                if ( rollback.restoreValueBeforeRead( instance, context ) == false )
                    return false;
                string fieldXML;
                if ( backend.readCurrentNodeXML( fieldXML ) == false )
                {
                    SW_LOG_ERROR_ID( "Serialization.OrphanUnkeepable", "'%#' could not be read and its source text cannot be kept as an orphan - the object is not read", prop._name.c_str() );
                    return false;
                }
                outListOrphan.erase( outListOrphan.begin() + static_cast<ptrdiff_t>( orphanCountBefore ), outListOrphan.end() );
                recordDroppedText( &outListOrphan, prop, fieldXML );
                return true;
            }

            /**
             * @brief `readXMLIntoInstance` 가 필드마다 나눠 쓰는 읽기 상태입니다.
             * @details 소프트 읽기(orphan 목록이 있음)는 읽지 못한 필드를 orphan 으로 넘기고 이어 읽는다. 그 필드는 읽기 전 값이다(바이너리 · JSON 과 같다).
             *          되돌리는 단위는 필드 하나다. 구조체 칸은 안쪽 읽기가 같은 규칙으로 안쪽 필드만 되돌리므로, 칸 자신은 담지 않는다.
             *          되돌릴 수 없으면(소유 포인터 목록, 코덱 결함) 그 뒤를 읽지 않고 객체째 실패한다(`_bObjectFailed`).
             */
            struct XMLReadState
            {
                MutableObjectAddress           _instance;
                const TypeInfo&                _typeInfo;
                IXMLBackend&                   _backend;
                const SerializeContext&        _context;
                vector<SchemaOrphanValue>*     _pOutListOrphan;
                vector<RestoredPropertyValue>* _pOutListRestored; ///< 되돌린 칸을 모을 곳(모든 깊이가 같은 목록) — 엄격 읽기는 nullptr
                bool                           _bContinuesAfterUnreadable;
                PropertyReadRollback           _rollback{};
                bool                           _bFieldError{ false };
                bool                           _bForbiddenField{ false };
                bool                           _bObjectFailed{ false };

                /** @brief 프로퍼티 이름 요소 안에 든 컨테이너 필드를 읽습니다. 요소가 없으면 기본값을 채웁니다. */
                void readContainerProperty( const PropertyInfo& prop )
                {
                    void* const pInstance = _instance.get();
                    void* const pPropPtr  = prop.getRawPtr( pInstance );
                    const bool  entered   = tryNameOrAlias( prop, [&]( const utf8* pName )
                       {
                        return _backend.pushChild( pName );
                    } );
                    if ( entered == false )
                    {
                        PropertySerializer::applyPropertyDefault( prop, MutableObjectAddress{ pInstance } );
                        return;
                    }
                    if ( _bContinuesAfterUnreadable && _rollback.keepValueBeforeRead( _typeInfo, prop, ObjectAddress{ pInstance }, _context ) == false )
                    {
                        _bObjectFailed = true;
                    }
                    else
                    {
                        const size_t          orphanCountBefore = _bContinuesAfterUnreadable ? _pOutListOrphan->size() : 0;
                        ContainerReader       reader( _backend, _context, _pOutListOrphan, _pOutListRestored, prop );
                        const FieldReadResult containerResult =
                            ContainerVisitor::toFieldResult( ContainerVisitor::read( MutableValueAddress{ pPropPtr }, prop.getContainerShape(), reader, _context ) );
                        switch ( containerResult )
                        {
                            case FieldReadResult::Read:
                            {
                                break;
                            }
                            case FieldReadResult::FieldFailed:
                            {
                                _bFieldError = true;
                                if ( _bContinuesAfterUnreadable )
                                    _bObjectFailed = restoreContainerField( _rollback, prop, _instance, _backend, _context, orphanCountBefore, *_pOutListOrphan ) == false;
                                break;
                            }
                            case FieldReadResult::ObjectRejected:
                            {
                                // 원소 안의 금지된 필드 · 되돌리지 못한 필드다. 칸을 되돌려 orphan 으로 넘기지 않고 객체째 실패한다.
                                _bFieldError   = true;
                                _bObjectFailed = true;
                                break;
                            }
                        }
                    }
                    _backend.popChild();
                }

                /** @brief 중첩 구조체 필드를 읽습니다. 요소가 없으면 기본값을 채웁니다. */
                void readNestedProperty( const PropertyInfo& prop, const TypeInfo& nestedType )
                {
                    void* const pInstance = _instance.get();
                    void* const pPropPtr  = prop.getRawPtr( pInstance );
                    const bool  entered   = tryNameOrAlias( prop, [&]( const utf8* pName )
                       {
                        return _backend.pushChild( pName );
                    } );
                    if ( entered == false )
                    {
                        PropertySerializer::applyPropertyDefault( prop, MutableObjectAddress{ pInstance } );
                        return;
                    }
                    // 소프트 읽기의 안쪽 실패는 안쪽 필드가 이미 되돌렸으므로 FieldFailed 는 엄격 읽기에서만 온다.
                    const FieldReadResult nestedResult = readNestedXMLIntoInstance( MutableObjectAddress{ pPropPtr }, nestedType, _backend, _context, _pOutListOrphan, _pOutListRestored );
                    switch ( nestedResult )
                    {
                        case FieldReadResult::Read:
                        {
                            break;
                        }
                        case FieldReadResult::FieldFailed:
                        {
                            _bFieldError = true;
                            break;
                        }
                        case FieldReadResult::ObjectRejected:
                        {
                            _bFieldError   = true;
                            _bObjectFailed = true;
                            break;
                        }
                    }
                    _backend.popChild();
                }

                /** @brief 속성 하나로 적힌 스칼라 필드를 읽습니다. 속성이 없으면 기본값을 채웁니다. */
                void readScalarProperty( const PropertyInfo& prop )
                {
                    void* const pInstance = _instance.get();
                    void* const pPropPtr  = prop.getRawPtr( pInstance );
                    string      strValue;
                    const bool  readOk = tryNameOrAlias( prop, [&]( const utf8* pName )
                     {
                        return _backend.readAttribute( pName, strValue );
                    } );
                    if ( readOk == false )
                    {
                        PropertySerializer::applyPropertyDefault( prop, MutableObjectAddress{ pInstance } );
                        return;
                    }
                    if ( _bContinuesAfterUnreadable && _rollback.keepValueBeforeRead( _typeInfo, prop, ObjectAddress{ pInstance }, _context ) == false )
                    {
                        _bObjectFailed = true;
                        return;
                    }
                    // 비트필드는 그 비트만 쓴다. 불리언이 아닌 글("ture")은 false 로 삼키지 않고 실패로 남긴다.
                    const bool bApplied = ( prop._bIsBitField == SW_TRUE ) ? PropertySerializer::applyPropertyText( prop, MutableObjectAddress{ pInstance }, strValue, _context )
                                                                           : parseTextValueCoerced( MutableValueAddress{ pPropPtr }, prop._typeName, prop.findValueBinding(), strValue, _context );
                    if ( bApplied == false )
                    {
                        _bFieldError = true;
                        recordDroppedText( _pOutListOrphan, prop, strValue );
                        if ( _bContinuesAfterUnreadable )
                            _bObjectFailed = _rollback.restoreValueBeforeRead( MutableObjectAddress{ pInstance }, _context ) == false;
                    }
                }
            };

            /**
             * @brief 지금 원소에서 @p typeInfo 의 필드를 읽습니다.
             * @return 금지된 필드가 있거나 되돌리지 못하면 ObjectRejected, 엄격 읽기(orphan 목록 없음)에서 읽지 못한 필드가 있으면 FieldFailed 입니다.
             *         소프트 읽기는 읽지 못한 필드를 orphan 으로 넘기고 Read 입니다.
             */
            [[nodiscard]] static FieldReadResult readXMLIntoInstance( const MutableObjectAddress instance, const TypeInfo& typeInfo, IXMLBackend& backend, const SerializeContext& context,
                                                                      vector<SchemaOrphanValue>* pOutListOrphan, vector<RestoredPropertyValue>* pOutListRestored )
            {
                XMLReadState state{ instance, typeInfo, backend, context, pOutListOrphan, pOutListRestored, pOutListOrphan != nullptr };

                // 쓰기(`writeXMLProperties`)와 같은 걷기다. 되돌리지 못한 칸이 나오면 남은 칸은 읽지 않는다.
                const ReflectPropertyVisitor propertyVisitor{ context.getTypeRegistry(), ReflectVisitOptions{} };
                (void)propertyVisitor.visitProperties( typeInfo, instance.get(), [&]( const ReflectVisitField& field )
                {
                    const PropertyInfo& prop = field._property;
                    // 이 목적이 다루지 않는 필드는 지금 값 그대로다(기본값을 채우지 않는다). 저작 파일의 런타임 상태는 로드 오류다.
                    if ( PropertySerializer::shouldSerializeProperty( typeInfo, prop, context ) == false )
                    {
                        if ( PropertySerializer::isForbiddenInFile( prop, context ) && hasXMLField( backend, prop ) )
                        {
                            PropertySerializer::reportForbiddenProperty( typeInfo, prop );
                            state._bForbiddenField = true;
                        }
                        return ReflectVisitFlow::Continue;
                    }
                    if ( prop._bIsContainer && prop.hasContainerWrapper() )
                    {
                        state.readContainerProperty( prop );
                    }
                    else
                    {
                        const TypeInfo* pNestedType = ValueSerializer::findNestedObjectType( prop._typeName, prop.findValueBinding(), context );
                        if ( pNestedType != nullptr )
                            state.readNestedProperty( prop, *pNestedType );
                        else
                            state.readScalarProperty( prop );
                    }
                    return state._bObjectFailed ? ReflectVisitFlow::Stop : ReflectVisitFlow::Continue;
                } );

                // 이 깊이에서 되돌린 칸을 루트의 목록에 더한다 — 범위 검사는 루트에서 한 번, 모든 깊이를 본다.
                if ( pOutListRestored != nullptr )
                    pOutListRestored->insert( pOutListRestored->end(), state._rollback.getRestoredValues().begin(), state._rollback.getRestoredValues().end() );

                // 금지된 필드는 소프트 읽기(orphan 목록)에서도 실패다 — orphan 으로 넘기면 경고 한 줄로 사라진다. 바깥 칸도 이것을 칸 실패로 낮추지 않는다.
                if ( state._bForbiddenField || state._bObjectFailed )
                    return FieldReadResult::ObjectRejected;
                if ( pOutListOrphan != nullptr )
                    return FieldReadResult::Read;
                return state._bFieldError ? FieldReadResult::FieldFailed : FieldReadResult::Read;
            }

            /** @brief 지금 원소에 프로퍼티 @p prop 의 속성이나 자식(지금 이름 또는 옛 이름)이 있으면 true 입니다. 읽는 위치는 그대로입니다. */
            static bool hasXMLField( IXMLBackend& backend, const PropertyInfo& prop )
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

            /** @brief 파일에 적힌 모르는 이름 하나를 orphan 으로 남깁니다. @p pOwnerTypeName 이 있으면 경고에 찍을 이름 앞에 붙입니다. */
            static void appendUnknownNameOrphan( const utf8* pWrittenName, const utf8* pText, const utf8* pOwnerTypeName,
                                                 vector<SchemaOrphanValue>& outListOrphan )
            {
                // 파일의 모르는 이름을 전역 이름 표에 넣지 않는다 — 아는 이름이면 그것을, 아니면 해시만 든다(`SchemaOrphanValue`).
                SchemaOrphanValue orphan;
                orphan._name     = hashed_string::findInterned( string_view{ pWrittenName } );
                orphan._nameHash = hashed_string::computeHash( string_view{ pWrittenName } );
                orphan._text     = pText != nullptr ? pText : "";
                // 버렸다고 알릴 때 찍을 이름 — 위의 `_name` 은 intern 된 이름일 때만 찬다
                if ( StringUtil::isNullOrEmpty( pOwnerTypeName ) == false )
                {
                    orphan._writtenName = pOwnerTypeName;
                    orphan._writtenName += '.';
                }
                orphan._writtenName += pWrittenName;
                outListOrphan.push_back( std::move( orphan ) );
            }

            /**
             * @brief 원소 @p node 의 속성 · 자식 가운데 읽기가 보지 않는 것을 orphan 으로 남깁니다 — 타입이 모르는 이름, 되풀이된 자식, 자리가 틀린 칸(속성이어야 할 값을 원소로, 또는 거꾸로).
             * @details 칸은 자리(`isElementProperty`)마다 첫 것만 읽는다. 남기지 않으면 적은 값이 알림 없이 사라지고 칸은 초기값이 된다 — 속성의 되풀이는 파싱이 거절한다(`XMLDocument`).
             * @param pOwnerTypeName 안쪽 원소면 그 타입 이름(경고에 붙는다), 루트면 nullptr 입니다.
             */
            static void appendUnknownXMLChildOrphans( XMLNode node, const TypeInfo& typeInfo, const SerializeContext& context,
                                                      vector<SchemaOrphanValue>* pOutListOrphan, const utf8* pOwnerTypeName = nullptr )
            {
                if ( pOutListOrphan == nullptr || node.isValid() == false )
                    return;

                // 이름은 철자 그대로 맞춘다 — 대소문자만 다른 태그 · 속성도 모르는 이름(orphan)이다.
                for ( XMLNode child = node.findChild( nullptr ); child.isValid(); child = child.findNextSibling( nullptr ) )
                {
                    const utf8* pChildName = child.getName();
                    if ( pChildName == nullptr )
                        continue;
                    if ( StringUtil::equals( pChildName, kSchemaVersionKey ) )
                        continue;
                    const PropertyInfo* pChildProperty = typeInfo.findPropertyByNameText( pChildName );
                    if ( pChildProperty != nullptr && isElementProperty( *pChildProperty, context ) )
                    {
                        const XMLNode repeated = child.findNextSibling( pChildName );
                        if ( repeated.isValid() )
                            appendUnknownNameOrphan( pChildName, repeated.getText(), pOwnerTypeName, *pOutListOrphan );
                        continue;
                    }
                    const utf8* pNameAttr = child.findAttribute( kXMLPropertyNameAttr );
                    if ( pNameAttr != nullptr && isNameKnown( typeInfo, pNameAttr ) )
                        continue;
                    appendUnknownNameOrphan( pChildName, child.getText(), pOwnerTypeName, *pOutListOrphan );
                }

                for ( XMLAttribute attr = node.getFirstAttribute(); attr.isValid(); attr = attr.getNext() )
                {
                    const utf8* pAttrName = attr.getName();
                    if ( pAttrName == nullptr )
                        continue;
                    if ( StringUtil::equals( pAttrName, kSchemaVersionKey ) )
                        continue;
                    const PropertyInfo* pAttributeProperty = typeInfo.findPropertyByNameText( pAttrName );
                    if ( pAttributeProperty != nullptr && isElementProperty( *pAttributeProperty, context ) == false )
                        continue;
                    appendUnknownNameOrphan( pAttrName, attr.getValue(), pOwnerTypeName, *pOutListOrphan );
                }
            }

            /**
             * @brief 백엔드가 가리키는 요소(문서 루트 또는 부르는 쪽이 고른 요소)를 소프트로 읽습니다. 버전 속성 · 값 · orphan 자식을 노드 하나로 다 합니다.
             * @details 씬 · 프리팹 로드가 엔티티마다 이 길로 간다 — 같은 글을 두 번 파싱하지 않는다(형제 `JSONSerializer::deserializeSoft` 도 문서 하나만 쓴다).
             */
            [[nodiscard]] static SoftReadResult readCurrentElementSoft( XMLDocumentBackend& backend, void* pInstance, const TypeInfo& typeInfo,
                                                                        vector<SchemaOrphanValue>* pOutListOrphan, uint32* pOutVersion, const SerializeContext& context )
            {
                const XMLNode root = backend.getDeserializationRoot();
                if ( root.isValid() == false )
                    return SoftReadResult::NotParsed;

                if ( pOutVersion != nullptr )
                {
                    *pOutVersion     = 0;
                    const utf8* pVer = root.findAttribute( kSchemaVersionKey );
                    if ( pVer != nullptr )
                    {
                        uint64 ver{ 0 };
                        // 읽지 못한 판을 0 으로 보면 옛 판 이주가 엉뚱한 문서에 돈다 — 거절한다.
                        if ( StringUtil::parseUint64( pVer, ver, 10 ) == false || ver > MathUtil::kMaxUInt32 )
                        {
                            SW_LOG_ERROR_ID( "Serialization.SchemaVersionUnreadable", "_schemaVersion '%#' of %# is not a 32-bit unsigned number - the document is not read", pVer,
                                             typeInfo._name.c_str() );
                            return SoftReadResult::Rejected;
                        }
                        *pOutVersion = static_cast<uint32>( ver );
                    }
                }

                // 칸 하나를 읽지 못해도 멈추지 않는다 — 루트의 모르는 자식과 범위 밖 값까지 모아야 부르는 쪽이 한 번에 다 알린다(C-60).
                vector<RestoredPropertyValue> listRestored;
                const bool                    bPropertiesRead = readXMLIntoInstance( MutableObjectAddress{ pInstance }, typeInfo, backend, context, pOutListOrphan, &listRestored ) == FieldReadResult::Read;

                if ( pOutListOrphan != nullptr )
                    appendUnknownXMLChildOrphans( root, typeInfo, context, pOutListOrphan );

                // 선언된 범위는 읽기 공통 끝에서 본다(바이너리 · JSON 과 같다). 되돌린 칸은 파일 값이 아니라 뺀다.
                const bool bWithinRange = PropertyConstraints::isWithinDeclaredRanges( typeInfo, ObjectAddress{ pInstance }, listRestored );
                return bPropertiesRead && bWithinRange ? SoftReadResult::Read : SoftReadResult::Rejected;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    struct XMLDocumentBackend::Impl
    {
        XMLDocument     _doc;
        XMLNode         _currentParent;
        vector<XMLNode> _listNodeStack;
    };

    XMLDocumentBackend::XMLDocumentBackend()
        : _impl{ make_unique<Impl>() }
    {
    }

    XMLDocumentBackend::~XMLDocumentBackend() = default;

    void XMLDocumentBackend::initializeXMLSerialization( const utf8* pRootTagName )
    {
        _impl->_doc.clear();
        string  tag           = XMLSerializerInternal::sanitizeTag( pRootTagName );
        XMLNode root          = _impl->_doc.appendRoot( tag.c_str() );
        _impl->_currentParent = root;
        _impl->_listNodeStack.push_back( root );
    }

    void XMLDocumentBackend::writeValue( const utf8* pTagName, const utf8* pValueString )
    {
        if ( _impl->_currentParent.isValid() == false )
            return;

        string  sTag = XMLSerializerInternal::sanitizeTag( pTagName );
        XMLNode node = _impl->_currentParent.appendChild( sTag.c_str() );
        if ( StringUtil::isNullOrEmpty( pValueString ) == false )
            node.setValue( pValueString );
    }

    void XMLDocumentBackend::writeAttribute( const utf8* pAttrName, const utf8* pValueString )
    {
        if ( _impl->_currentParent.isValid() == false )
            return;

        string sName = XMLSerializerInternal::sanitizeTag( pAttrName );
        _impl->_currentParent.appendAttribute( sName.c_str(), pValueString != nullptr ? pValueString : "" );
    }

    void XMLDocumentBackend::beginMap( const utf8* pTagName )
    {
        if ( _impl->_currentParent.isValid() == false )
            return;

        string  sTag = XMLSerializerInternal::sanitizeTag( pTagName );
        XMLNode node = _impl->_currentParent.appendChild( sTag.c_str() );
        _impl->_listNodeStack.push_back( node );
        _impl->_currentParent = node;
    }

    void XMLDocumentBackend::endMap()
    {
        if ( _impl->_listNodeStack.size() > 1 )
        {
            _impl->_listNodeStack.pop_back();
            _impl->_currentParent = _impl->_listNodeStack.back();
        }
    }

    string XMLDocumentBackend::endSerialize()
    {
        return _impl->_doc.saveToString();
    }

    XMLNode IXMLBackend::getCurrentNode() const
    {
        return XMLNode{};
    }

    XMLNode XMLDocumentBackend::getCurrentNode() const
    {
        return _impl->_currentParent;
    }

    XMLNode XMLDocumentBackend::getDeserializationRoot() const
    {
        // 스택의 바닥이 `initializeXMLDeserialization` 이 찾은 루트다. `pushChild` 로 내려가
        // 있어도 루트는 그대로 바닥에 있다.
        if ( _impl->_listNodeStack.empty() )
            return XMLNode{};
        return _impl->_listNodeStack.front();
    }

    bool XMLDocumentBackend::initializeXMLDeserialization( string_view xmlStr, const utf8* pRootTagName )
    {
        _impl->_doc.clear();
        if ( xmlStr.empty() )
            return false;

        if ( _impl->_doc.parse( xmlStr ) == false )
            return false;

        return initializeFromElement( XMLSerializerInternal::findNamedRoot( _impl->_doc, pRootTagName ) );
    }

    bool XMLDocumentBackend::initializeFromElement( const XMLNode& element )
    {
        _impl->_listNodeStack.clear();
        _impl->_currentParent = element;
        if ( element.isValid() == false )
            return false;
        _impl->_listNodeStack.push_back( element );
        return true;
    }

    bool XMLDocumentBackend::readValue( const utf8* pTagName, string& outValue )
    {
        if ( _impl->_currentParent.isValid() == false )
            return false;

        string  sTag = XMLSerializerInternal::sanitizeTag( pTagName );
        XMLNode node = _impl->_currentParent.findChild( sTag.c_str() );
        if ( node.isValid() == false )
            return false;

        outValue = node.getText() != nullptr ? node.getText() : "";
        return true;
    }

    bool XMLDocumentBackend::readAttribute( const utf8* pAttrName, string& outValue )
    {
        if ( _impl->_currentParent.isValid() == false )
            return false;

        string      sName = XMLSerializerInternal::sanitizeTag( pAttrName );
        const utf8* pVal  = _impl->_currentParent.findAttribute( sName.c_str() );
        if ( pVal == nullptr )
            return false;

        outValue = pVal;
        return true;
    }

    bool XMLDocumentBackend::pushChild( const utf8* pTagName )
    {
        if ( _impl->_currentParent.isValid() == false )
            return false;

        string  sTag  = XMLSerializerInternal::sanitizeTag( pTagName );
        XMLNode child = _impl->_currentParent.findChild( sTag.c_str() );
        if ( child.isValid() == false )
            return false;

        _impl->_listNodeStack.push_back( child );
        _impl->_currentParent = child;
        return true;
    }

    bool XMLDocumentBackend::pushFirstChild()
    {
        if ( _impl->_currentParent.isValid() == false )
            return false;
        XMLNode child = _impl->_currentParent.findChild( nullptr );
        if ( child.isValid() == false )
            return false;
        _impl->_listNodeStack.push_back( child );
        _impl->_currentParent = child;
        return true;
    }

    void XMLDocumentBackend::writeText( const utf8* pText )
    {
        if ( _impl->_currentParent.isValid() && pText != nullptr )
            _impl->_currentParent.setValue( pText );
    }

    bool XMLDocumentBackend::readText( string& outText )
    {
        if ( _impl->_currentParent.isValid() == false )
            return false;
        const utf8* pText = _impl->_currentParent.getText();
        outText           = ( pText != nullptr ) ? pText : "";
        return true;
    }

    bool XMLDocumentBackend::readCurrentNodeXML( string& outXML )
    {
        if ( _impl->_currentParent.isValid() == false )
            return false;
        outXML = _impl->_currentParent.toString();
        return outXML.empty() == false;
    }

    void XMLDocumentBackend::writeRawElement( string_view xml )
    {
        if ( _impl->_currentParent.isValid() == false || xml.empty() )
            return;
        XMLDocument rawDoc;
        if ( rawDoc.parse( xml, "<kept element>" ) == false )
            return;
        const XMLNode rawRoot = rawDoc.getRoot();
        if ( rawRoot.isValid() )
            (void)_impl->_currentParent.appendClone( rawRoot );
    }

    bool XMLDocumentBackend::iterateChildren( const XMLChildVisitDelegate& callback )
    {
        if ( _impl->_currentParent.isValid() == false || callback.isBound() == false )
            return false;

        const XMLNode parent = _impl->_currentParent;
        bool          bAny{ false };
        for ( XMLNode child = parent.findChild( nullptr ); child.isValid(); child = child.findNextSibling( nullptr ) )
        {
            // 콜백이 도는 동안 그 자식이 현재 노드가 되어야 재귀 순회가 가능하다.
            _impl->_listNodeStack.push_back( child );
            _impl->_currentParent = child;

            const utf8* pName = child.getName();
            callback( string_view( pName != nullptr ? pName : "" ) );
            bAny = true;

            _impl->_listNodeStack.pop_back();
            _impl->_currentParent = parent;
        }
        return bAny;
    }

    void XMLDocumentBackend::popChild()
    {
        if ( _impl->_listNodeStack.size() <= 1 )
            return;
        _impl->_listNodeStack.pop_back();
        _impl->_currentParent = _impl->_listNodeStack.back();
    }

    string XMLSerializer::serialize( const void* pInstance, const TypeInfo& typeInfo,
                                     IXMLBackend& backend, const SerializeContext& context )
    {
        backend.initializeXMLSerialization( typeInfo._name.c_str() );
        XMLSerializerInternal::writeXMLProperties( ObjectAddress{ pInstance }, typeInfo, backend, context );
        return backend.endSerialize();
    }

    bool XMLSerializer::deserialize( void* pInstance, const TypeInfo& typeInfo,
                                     IXMLBackend& backend, string_view xmlStr,
                                     const SerializeContext& context )
    {
        if ( xmlStr.empty() )
            return false;

        if ( backend.initializeXMLDeserialization( xmlStr, typeInfo._name.c_str() ) == false )
            return false;

        // 칸을 읽기 전에 쥔다. 노드를 내줄 수 없는 백엔드는 무효 노드라 모르는 자식을 보지 않는다(`IXMLBackend::getCurrentNode`).
        const XMLNode root = backend.getCurrentNode();
        if ( XMLSerializerInternal::readXMLIntoInstance( MutableObjectAddress{ pInstance }, typeInfo, backend, context, nullptr, nullptr ) != FieldReadResult::Read )
            return false;

        vector<SchemaOrphanValue> listOrphan;
        if ( root.isValid() )
            XMLSerializerInternal::appendUnknownXMLChildOrphans( root, typeInfo, context, &listOrphan );
        if ( listOrphan.empty() == false )
            return false;
        // 선언된 범위는 읽기 공통 끝에서 본다(바이너리 · JSON 과 같다).
        return PropertyConstraints::isWithinDeclaredRanges( typeInfo, ObjectAddress{ pInstance } );
    }

    string XMLSerializer::serialize( const void* pInstance, const TypeInfo& typeInfo, const SerializeContext& context )
    {
        XMLDocumentBackend backend;
        return serialize( pInstance, typeInfo, backend, context );
    }

    bool XMLSerializer::deserialize( void* pInstance, const TypeInfo& typeInfo, string_view xmlStr, const SerializeContext& context )
    {
        return readStrict( pInstance, typeInfo, xmlStr, context ).report( typeInfo._name.c_str() );
    }

    StrictRead XMLSerializer::readStrict( void* pInstance, const TypeInfo& typeInfo, string_view xmlStr, const SerializeContext& context )
    {
        XMLDocument document;
        if ( xmlStr.empty() || document.parse( xmlStr ) == false )
            return StrictRead( typeInfo, SoftReadResult::NotParsed, {}, {} );
        const XMLNode root = findDocumentRoot( document, typeInfo );
        if ( root.isValid() == false )
            return StrictRead( typeInfo, SoftReadResult::NotParsed, {}, {} );
        return readStrictElement( pInstance, typeInfo, root, context );
    }

    StrictRead XMLSerializer::readStrictElement( void* pInstance, const TypeInfo& typeInfo, const XMLNode& element, const SerializeContext& context )
    {
        vector<SchemaOrphanValue> listOrphan;
        const SoftReadResult      result = deserializeElementSoft( pInstance, typeInfo, element, &listOrphan, nullptr, context );
        // 필수 칸은 초기값으로 대신하지 않는다(구조체 칸 · 목록 원소 안까지).
        vector<string> listMissing;
        if ( result != SoftReadResult::NotParsed )
            collectMissingRequired( element, typeInfo, listMissing );
        return StrictRead( typeInfo, result, std::move( listOrphan ), std::move( listMissing ) );
    }

    XMLNode XMLSerializer::findDocumentRoot( const XMLDocument& document, const TypeInfo& typeInfo )
    {
        return XMLSerializerInternal::findNamedRoot( document, typeInfo._name.c_str() );
    }

    void XMLSerializer::collectMissingRequired( const XMLNode& element, const TypeInfo& typeInfo, vector<string>& outListPath, const string& prefix )
    {
        for ( const PropertyInfo& prop : typeInfo.getPropertiesWithBase() )
        {
            StringBuilder<constant::buffer::kMax256> pathBuilder;
            if ( prefix.empty() == false )
                pathBuilder.appendFormat( "%#.", prefix );
            pathBuilder.append( prop._name.c_str() );
            const string      path       = string( pathBuilder.view() );
            const XMLNode     child      = element.findChild( prop._name.c_str() );
            const utf8* const pAttribute = element.findAttribute( prop._name.c_str() );
            const bool        bWritten   = pAttribute != nullptr || child.isValid();
            // 스칼라는 속성으로 적힌다 — 그 글로 빈 이름을 가른다(판정은 JSON 과 한 함수).
            const string_view attributeText = pAttribute != nullptr ? string_view( pAttribute ) : string_view{};
            if ( PropertyConstraints::isRequiredValueMissing( prop, bWritten, pAttribute != nullptr ? &attributeText : nullptr, RequiredScope::Root ) )
            {
                outListPath.push_back( path );
                continue;
            }
            if ( bWritten == false )
                continue;
            if ( child.isValid() == false )
                continue;
            if ( PropertyConstraints::isRequiredEnumTable( prop ) )
            {
                vector<string_view> listWrittenKey;
                for ( XMLNode entry = child.findChild(); entry.isValid(); entry = entry.findNextSibling() )
                {
                    if ( const utf8* const pKey = entry.findAttribute( kXMLKeyAttr ) )
                        listWrittenKey.push_back( pKey );
                }
                PropertyConstraints::collectMissingEnumKeys( prop, listWrittenKey, path, outListPath );
            }
            const bool      bContainer = prop._bIsContainer == SW_TRUE;
            const TypeInfo* pNested    = ValueSerializer::findNestedObjectType( bContainer ? prop._elementTypeName : prop._typeName, bContainer ? prop.findElementBinding() : prop.findValueBinding(), SerializeContext::getDefault( SerializePurpose::Authoring ) );
            if ( bContainer == false )
            {
                if ( pNested != nullptr )
                    collectMissingRequired( child, *pNested, outListPath, path );
                continue;
            }
            size_t elementIndex{ 0 };
            for ( XMLNode item = child.findChild(); item.isValid(); item = item.findNextSibling(), ++elementIndex )
            {
                // 소유 포인터 목록(컴포넌트 목록)은 태그 이름이 런타임 타입이다(`readOwnedPointer` 와 같은 규칙) — 그 타입의 필수 칸을 본다.
                const utf8* const   pTagName = item.getName();
                const hashed_string tagType  = StringUtil::isNullOrEmpty( pTagName ) ? hashed_string{} : hashed_string::findInterned( pTagName );
                const TypeInfo*     pTagInfo = tagType.empty() ? nullptr : engine::getSubsystem<TypeRegistry>().findType( tagType );
                const TypeInfo*     pItem    = pTagInfo != nullptr ? pTagInfo : pNested;
                if ( pItem == nullptr )
                    continue;
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%#[%#]", path, static_cast<uint64>( elementIndex ) );
                if ( pTagInfo != nullptr )
                    textBuilder.appendFormat( "(%#)", pTagInfo->_name.c_str() ); // 어느 컴포넌트인지 경로에 남긴다
                collectMissingRequired( item, *pItem, outListPath, string( textBuilder.view() ) );
            }
        }
    }

    bool XMLSerializer::saveToFile( const AbsolutePath& absPath, const void* pInstance, const TypeInfo& typeInfo,
                                    const SerializeContext& context )
    {
        if ( absPath.empty() )
            return false;
        // 직렬화가 글을 못 만들면 빈 글이다 - 그대로 쓰면 있던 파일이 비워진다.
        const string text = serialize( pInstance, typeInfo, context );
        if ( text.empty() )
        {
            SW_LOG_ERROR_ID( "Serialization.EmptyOutput", "Serializing %# produced no XML - %# was not written", typeInfo._name.c_str(), absPath.c_str() );
            return false;
        }
        // 빈 칸을 뺐을 수 있다(`SkipIfEmpty`) — 같은 객체를 빈 칸까지 쓴 짝을 함께 넘긴다.
        SerializeContext completeContext = context;
        completeContext.setWriteEmptyValues( true );
        const string completeText = serialize( pInstance, typeInfo, completeContext );
        return AssetComposer::saveText( absPath, AssetSaveText::makeWithComplete( text, completeText ) );
    }

    bool XMLSerializer::loadFromAsset( const AssetID& assetID, void* pInstance, const TypeInfo& typeInfo, const SerializeContext& context )
    {
        string text;
        // 낱개 파일 허용 정책은 `AssetIO` 한 곳이 본다(OS 절대 경로 · 작업 경로도 거기서 읽는다) — 실패 뒤 디스크를 다시 읽지 않는다.
        if ( AssetIO::readTextAsset( assetID, text ) == false )
            return false;
        // 부모를 가리키면 한 벌로 펼친 뒤 읽는다(`AssetComposer`).
        string flatText;
        bool   bComposed = false;
        if ( AssetComposer::compose( text, assetID.view(), AssetComposeContext::forType( typeInfo ).withAsset( assetID ), flatText, bComposed ) == false )
            return false;
        return deserialize( pInstance, typeInfo, bComposed ? flatText : text, context );
    }

    SoftReadResult XMLSerializer::deserializeSoft( void* pInstance, const TypeInfo& typeInfo, string_view xmlStr,
                                                   vector<SchemaOrphanValue>* pOutListOrphan, uint32* pOutVersion,
                                                   const SerializeContext& context )
    {
        if ( xmlStr.empty() )
            return SoftReadResult::NotParsed;

        XMLDocumentBackend backend;
        if ( backend.initializeXMLDeserialization( xmlStr, typeInfo._name.c_str() ) == false )
            return SoftReadResult::NotParsed;
        return XMLSerializerInternal::readCurrentElementSoft( backend, pInstance, typeInfo, pOutListOrphan, pOutVersion, context );
    }

    SoftReadResult XMLSerializer::deserializeElementSoft( void* pInstance, const TypeInfo& typeInfo, const XMLNode& element,
                                                          vector<SchemaOrphanValue>* pOutListOrphan, uint32* pOutVersion,
                                                          const SerializeContext& context )
    {
        XMLDocumentBackend backend;
        if ( backend.initializeFromElement( element ) == false )
            return SoftReadResult::NotParsed;
        return XMLSerializerInternal::readCurrentElementSoft( backend, pInstance, typeInfo, pOutListOrphan, pOutVersion, context );
    }

    expected<string> XMLSerializer::serializeVersioned( uint32 version, const void* pInstance, const TypeInfo& typeInfo,
                                                        const SerializeContext& context )
    {
        XMLDocumentBackend backend;
        backend.initializeXMLSerialization( typeInfo._name.c_str() );
        serializeVersionedInto( backend, version, pInstance, typeInfo, context );
        string text = backend.endSerialize();
        if ( text.empty() )
            return unexpected( Error{ ErrorKind::ExternalFailure, "XML document could not be written", typeInfo._name.c_str() } );
        return text;
    }

    void XMLSerializer::serializeVersionedInto( IXMLBackend& backend, uint32 version, const void* pInstance,
                                                const TypeInfo& typeInfo, const SerializeContext& context )
    {
        const string verStr = to_string( version );
        backend.writeAttribute( kSchemaVersionKey, verStr.c_str() );
        XMLSerializerInternal::writeXMLProperties( ObjectAddress{ pInstance }, typeInfo, backend, context );
    }

    bool XMLSerializer::deserializeVersioned( void* pInstance, const TypeInfo& typeInfo,
                                              string_view xmlStr, uint32 currentVersion, const SerializeContext& context )
    {
        // 절차는 JSON · XML · Binary 가 공통이다(`runVersionedDeserialize`). 여기서 정하는 것은 두 가지뿐이다.
        // 버전이 어디서 오는가(본문 안의 `_schemaVersion`)와 orphan 만 있을 때의 정책이다.
        return runVersionedDeserialize(
            0, MutableObjectAddress{ pInstance }, typeInfo, currentVersion,
            SchemaVersionSource::Payload, SchemaOrphanPolicy::Ignore,
            SW_DELEGATE_LAMBDA( SoftDeserializeFn,
                                [&]( const MutableObjectAddress target, const TypeInfo& targetType, vector<SchemaOrphanValue>& listOrphan, uint32& outSoftVersion ) -> bool
        {
            return deserializeSoft( target.get(), targetType, xmlStr, &listOrphan, &outSoftVersion, context ) == SoftReadResult::Read;
        } ) );
    }

} // namespace sw
