#include "pch.h"

#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/RawJSONText.h"
#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/ObjectReadSession.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/Data/Serialization/Serializer/StrictReadResult.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct JSONSerializerInternal
        {
            /** @brief 객체로 읽힌 @p root 를 엄격하게 읽습니다(엄격한 `deserialize` 의 몸통). */
            [[nodiscard]] static StrictReadResult readStrictRoot( const JSONValue& root, void* pInstance, const TypeInfo& typeInfo, const SerializeContext& context )
            {
                if ( pInstance == nullptr || root.isObject() == false )
                    return StrictReadResult( typeInfo, SerializeReadResult::NotParsed, {}, {} );
                vector<SchemaOrphanValue> listOrphan;
                const SerializeReadResult result = JSONSerializer::readObject( root, pInstance, typeInfo, &listOrphan, nullptr, context ) == FieldReadResult::Read ? SerializeReadResult::Read : SerializeReadResult::Rejected;
                // 필수 칸은 초기값으로 대신하지 않는다.
                vector<string> listMissing;
                JSONSerializer::collectMissingRequired( root, typeInfo, listMissing );
                return StrictReadResult( typeInfo, result, std::move( listOrphan ), std::move( listMissing ) );
            }

            /**
             * @brief 본문을 소프트로 읽습니다. 본문이 JSON 객체가 아니면 `NotParsed`, 객체를 읽은 뒤의 실패(범위 밖 · orphan 목록 없이 읽지 못한 칸)는 `Rejected` 입니다.
             * @details `readObject` 는 실패해도 모든 키를 지난 뒤 돌아온다. @p pOutVersion 에는 `_schemaVersion` 을 적는다(없으면 0).
             */
            [[nodiscard]] static SerializeReadResult readSoft( void* pInstance, const TypeInfo& typeInfo, string_view jsonString, vector<SchemaOrphanValue>* pOutListOrphan,
                                                               uint32* pOutVersion, const SerializeContext& context )
            {
                JSONDocument doc;
                const bool   bNotObject = pInstance == nullptr || doc.parse( jsonString ) == false || doc.getRoot().isObject() == false;
                if ( bNotObject )
                    return SerializeReadResult::NotParsed;
                return JSONSerializer::readObject( doc.getRoot(), pInstance, typeInfo, pOutListOrphan, pOutVersion, context ) == FieldReadResult::Read ? SerializeReadResult::Read
                                                                                                                                                       : SerializeReadResult::Rejected;
            }

            /**
             * @brief 쓰기 옵션대로 @p doc 의 루트 객체를 채웁니다. 버전 머리는 첫 키 `_schemaVersion` 이다.
             * @return 모르는 칸 다시 싣기(`SerializeWriteParams::withUnknown`)를 받으면 오류입니다. 텍스트 형식은 그 바이트를 실을 자리가 없다.
             */
            [[nodiscard]] static expected<void> writeJSONDocument( JSONDocument& doc, const void* pInstance, const TypeInfo& typeInfo, const SerializeWriteParams& params,
                                                                   const SerializeContext& context )
            {
                if ( params.getUnknown() != nullptr )
                    return unexpected( Error{ Error::Type::InvalidArgument, "kept unknown fields are written only by BinarySerializer", typeInfo._name.c_str() } );
                JSONValue root = doc.makeObject();
                if ( params.hasVersionHeader() )
                    root.set( kSchemaVersionKey ).setUint( params.getVersion() );
                if ( pInstance != nullptr )
                    writeProperties( root, pInstance, typeInfo, context );
                return {};
            }

            /** @brief 옵션의 들여쓰기를 `JSONDocument::dump` 의 값으로 바꿉니다. 0 은 한 줄입니다. */
            [[nodiscard]] static int32 toDumpIndent( const SerializeWriteParams& params )
            {
                return params.getIndentSpaces() == 0 ? JSONValue::kCompactIndent : static_cast<int32>( params.getIndentSpaces() );
            }

            /**
             * @brief orphan 에 담을 @p field 의 원문입니다. 글로 못 쓰는 값(잘못된 UTF-8)은 경고를 남기고 비어 있습니다(값을 버린다).
             * @details 파서는 잘못된 UTF-8 을 받지 않으므로 읽은 글에서는 생기지 않는다 — `setString` 으로 손으로 넣은 값만 닿는다.
             */
            [[nodiscard]] static optional<string> dumpOrphanText( const JSONValue& field, string_view name )
            {
                expected<string> text = field.dump();
                if ( text.has_value() == false )
                {
                    SW_LOG_WARNING_ID( "Serialization.OrphanNotWritable", "'%#' could not be kept as JSON text: %# - value dropped", name, text.error() );
                    return nullopt;
                }
                return std::move( *text );
            }

            /** @brief 문서를 글로 씁니다. 못 쓰면(잘못된 UTF-8 문자열 칸) 타입 이름을 앞에 붙인 오류입니다. */
            [[nodiscard]] static expected<string> dumpDocument( const JSONDocument& doc, const TypeInfo& typeInfo, int32 indent )
            {
                expected<string> text = doc.dump( indent );
                if ( text.has_value() == false )
                    text.error().prependDetail( ": " ).prependDetail( typeInfo._name.c_str() );
                return text;
            }

            /** @brief 값의 내장형 자리입니다. 묶음 없이 이름으로 찾은 길은 자리를 모르므로(`findValueCodecs`) 그때만 정규 이름으로 찾는다. */
            static ReflectBuiltinIndex findBuiltinIndex( const ValueSerializer::ValueCodecs& codecs, const SerializeContext& context )
            {
                return codecs._builtinIndex != ReflectBuiltinIndex::kNone ? codecs._builtinIndex : ReflectBuiltinInfo::findBuiltinIndex( codecs.getHandlerName(), context.getTypeRegistry() );
            }

            /**
             * @brief 구조체가 아닌 값 하나를 JSON 스칼라로 씁니다. 내장 불리언 · 수 형식만 JSON 불리언 · 수가 되고 나머지는 문자열입니다.
             * @details 갈래는 형식(`ReflectBuiltinType`)으로 정한다. 글 처리기 값 `1E5` · `007` · `true` 를 글 생김새로 수 · 불리언으로 바꿔 쓰면
             *          읽을 때 `dump()` 가 다른 글(`100000.0` · `7`)을 돌려줘 왕복이 깨진다.
             *          8 KiB 글 버퍼는 인라인하지 않는 이 함수에만 둔다. 구조체 재귀(`writeJSONValue` → `writeObject`)의 프레임마다 쌓이지 않게.
             */
            SW_NOINLINE static void writeJSONScalar( JSONValue destination, const ValueAddress value, const hashed_string& typeName, const ReflectValueBinding* pBinding,
                                                     const ValueSerializer::ValueCodecs& codecs, const SerializeContext& context )
            {
                const ReflectBuiltinIndex builtinIndex = findBuiltinIndex( codecs, context );
                if ( builtinIndex == ReflectBuiltinIndex::kstring )
                {
                    destination.setString( static_cast<const string*>( value.get() )->c_str() ); // JSON 글은 경계가 있다. 글 처리기의 따옴표 규칙을 거치지 않는다(읽기도 같다)
                    return;
                }
                StringBuilder<constant::buffer::kMax8192> text;
                ValueSerializer::valueToText( text, value, typeName, context, pBinding );
                const ReflectBuiltinType builtinClass = ReflectBuiltinInfo::getBuiltinType( builtinIndex );
                // atomic 은 갈래가 Other 라 atomic_bool 만 따로 불리언으로 쓴다(읽기는 글 처리기라 어느 쪽이든 받는다).
                if ( builtinClass == ReflectBuiltinType::Bool || builtinIndex == ReflectBuiltinIndex::katomic_bool )
                {
                    bool bValue{ false };
                    if ( StringUtil::tryParseBool( text.view(), bValue ) )
                        destination.setBool( bValue );
                    else
                        destination.setString( text.view() ); // 읽지 못한 글을 false 로 바꿔 쓰지 않는다. 읽기가 거절하고 알린다
                    return;
                }
                // 시각(Ticks)은 숫자 갈래가 아니지만 글이 int64 칸과 같은 정수라 JSON 수로 쓴다(int64 에서 옮긴 칸의 파일이 그대로 읽힌다).
                const bool bJSONNumber = builtinClass == ReflectBuiltinType::Number || ReflectBuiltinTraitTable::get( builtinIndex )._layout == ReflectBuiltinLayout::Ticks;
                if ( bJSONNumber )
                {
                    // JSON 수 문법이 아닌 글(NaN · inf)은 아래에서 문자열로 남는다.
                    JSONDocument parsed;
                    if ( parsed.tryParse( text.view() ) && parsed.getRoot().isNumber() )
                    {
                        destination.assignFrom( parsed.getRoot() );
                        return;
                    }
                }
                destination.setString( text.view() );
            }

            // 주소는 값 자체다(프로퍼티 오프셋을 더한 뒤). 객체 주소는 `writeProperty` 가 받는다.
            static void writeJSONValue( JSONValue destination, const ValueAddress value, const hashed_string& typeName, const ReflectValueBinding* pBinding, const SerializeContext& context )
            {
                if ( destination.isValid() == false )
                    return;
                if ( RawJSONText::isRawType( typeName ) )
                {
                    // 컨테이너 원소 · optional 의 원문이다. 빈 원문은 null 로 남는다(칸은 `writeProperty` 가 키째 뺀다).
                    const string& rawText = static_cast<const RawJSONText*>( value.get() )->_text;
                    if ( rawText.empty() == false && destination.assignRawText( rawText ) == false )
                        SW_LOG_ERROR_ID( "JSONSerializer.RawTextInvalid", "원소의 원문이 JSON 이 아니라 null 로 썼다" );
                    return;
                }

                // 묶음(`pBinding`)이 있으면 이름 조회 없이 고른다(`ValueSerializer::findValueCodecs`). 글 처리기 · 열거형이 구조체보다 앞선다(`valueToText` 와 같은 차례).
                const ValueSerializer::ValueCodecs codecs        = ValueSerializer::findValueCodecs( typeName, pBinding, context );
                const bool                         bWritesAsText = codecs.findTextWriter( context ) != nullptr || codecs.findEnum( context ) != nullptr;
                if ( bWritesAsText == false )
                {
                    if ( const TypeInfo* pStructInfo = codecs.findStructType( context ) )
                    {
                        JSONSerializer::writeObject( destination, value.get(), *pStructInfo, context );
                        return;
                    }
                }
                writeJSONScalar( destination, value, typeName, pBinding, codecs, context );
            }

            /** @brief 컨테이너를 자연스러운 JSON 으로 적습니다 — 시퀀스는 배열, 맵은 오브젝트, 소유 포인터 원소만 `{ "TypeName": {...} }` 로 감쌉니다. */
            class ContainerWriter final : public ContainerVisitor::IWriter
            {
            public:
                ContainerWriter( const JSONValue& root, const SerializeContext& context, const NestedContainerInfo& shape )
                    : _listSlot{}
                    , _context{ context }
                    , _shape{ shape }
                {
                    _listSlot.push_back( root );
                }

                void beginSequence( size_t ) override { _listSlot.back().setArray(); }
                void endSequence() override {}
                void beginMap( size_t ) override { _listSlot.back().setObject(); }
                void endMap() override {}

                // `JSONValue` 는 빌린 포인터다 — 같은 부모에 새 키 · 원소를 더하면 앞서 꺼낸 형제 핸들이 죽으므로, 꺼낸 자리는 다 채운 뒤 버린다(스택).
                void beginMapEntry( const ValueAddress key, const hashed_string& keyTypeName ) override
                {
                    StringBuilder<constant::buffer::kMax8192> keyText;
                    ValueSerializer::valueToText( keyText, key, keyTypeName, _context, _shape.findBinding( keyTypeName ) );
                    const JSONValue entry = _listSlot.back().set( keyText.view() );
                    _listSlot.push_back( entry );
                }

                void endMapEntry() override { _listSlot.pop_back(); }

                void beginNestedContainer( const ContainerSlot slot ) override
                {
                    if ( slot == ContainerSlot::SequenceElement )
                    {
                        const JSONValue element = _listSlot.back().appendElement();
                        _listSlot.push_back( element );
                    }
                }

                void endNestedContainer( const ContainerSlot slot ) override
                {
                    if ( slot == ContainerSlot::SequenceElement )
                        _listSlot.pop_back();
                }

                void writeOwnedPointer( const ObjectAddress object ) override
                {
                    const void* const pObject = object.get();
                    if ( pObject == nullptr )
                        return; // 널 원소는 배열에 넣지 않는다
                    // 맡아 둔 원소(모르는 타입)는 읽은 원문 그대로 다시 쓴다.
                    SerializeContext::OpaqueElementView opaque{};
                    if ( _context.tryGetOpaqueElement( pObject, opaque ) && opaque._format == SerializeFormat::JSON )
                    {
                        JSONDocument rawDoc;
                        if ( rawDoc.tryParse( opaque._text ) )
                        {
                            _listSlot.back().appendElement().assignFrom( rawDoc.getRoot() );
                            return;
                        }
                    }
                    const TypeInfo* pRuntimeType = _context.findRuntimeTypeInfo( pObject );
                    if ( pRuntimeType == nullptr )
                        return; // 쓰지 않는 원소는 XML 처럼 자리도 남기지 않는다
                    const JSONValue destination = _listSlot.back().appendElement();
                    destination.setObject();
                    const JSONValue body = destination.set( pRuntimeType->_name.c_str() );
                    JSONSerializer::writeObject( body, pObject, *pRuntimeType, _context );
                    body.set( kSchemaVersionKey ).setUint( 0 );
                }

                // 값 구조체는 타입 래핑 없이 본문을 그대로 쓴다(리더도 본문만 받는다).
                void writeValueObject( const ValueAddress value, const hashed_string&, const TypeInfo& typeInfo, const ContainerSlot slot ) override
                {
                    JSONSerializer::writeObject( openElementSlot( slot ), value.get(), typeInfo, _context );
                }

                void writeScalar( const ValueAddress value, const hashed_string& typeName, const ContainerSlot slot ) override
                {
                    writeJSONValue( openElementSlot( slot ), value, typeName, _shape.findBinding( typeName ), _context );
                }

            private:
                /** @brief 원소 하나를 적을 자리입니다 — 시퀀스면 새 배열 원소, 맵 값이면 항목이 연 자리입니다. */
                JSONValue openElementSlot( const ContainerSlot slot ) const
                {
                    if ( slot == ContainerSlot::SequenceElement )
                        return _listSlot.back().appendElement();
                    return _listSlot.back();
                }

            private:
                small_vector<JSONValue, 4> _listSlot;
                const SerializeContext&    _context;
                NestedContainerInfo        _shape; ///< 맨 바깥 단계의 원소 · 키 묶음(`findBinding`)
            };

            /** @brief 컨테이너를 자연스러운 JSON 에서 읽습니다. 모양이 다른 값(배열 자리에 글)은 그 칸만 실패입니다 — 다음 자리는 압니다. */
            class ContainerReader final : public ContainerVisitor::IReader
            {
            public:
                ContainerReader( const JSONValue& root, const SerializeContext& context, vector<SchemaOrphanValue>* pOutListOrphan,
                                 const PropertyInfo& propForOrphan )
                    : _listCursor{}
                    , _pCurrentKey{ nullptr }
                    , _context{ context }
                    , _pOutListOrphan{ pOutListOrphan }
                    , _propForOrphan{ propForOrphan }
                    , _shape{ propForOrphan._container }
                {
                    _listCursor.push_back( root );
                }

                ContainerReadResult beginSequence( size_t& outCountHint ) override
                {
                    const JSONValue& current = _listCursor.back();
                    if ( current.isArray() == false )
                        return ContainerReadResult::FieldFailed;
                    outCountHint = current.size();
                    return ContainerReadResult::Read;
                }

                ContainerReadResult beginMap( size_t& outCountHint ) override
                {
                    outCountHint = 0;
                    return _listCursor.back().isObject() ? ContainerReadResult::Read : ContainerReadResult::FieldFailed;
                }

                ContainerReadResult forEachElement( const ContainerElementVisitDelegate& visit ) override
                {
                    const JSONValue     container = _listCursor.back();
                    ContainerReadResult total{ ContainerReadResult::Read };
                    if ( container.isArray() )
                    {
                        for ( size_t elementIndex = 0; elementIndex < container.size() && ContainerVisitor::shouldStopReading( total ) == false; ++elementIndex )
                        {
                            _listCursor.push_back( container.at( elementIndex ) );
                            total = ContainerVisitor::mergeResult( total, visit( elementIndex ) );
                            _listCursor.pop_back();
                        }
                        return total;
                    }
                    const vector<string> listKey = container.getMemberNames();
                    for ( size_t entryIndex = 0; entryIndex < listKey.size() && ContainerVisitor::shouldStopReading( total ) == false; ++entryIndex )
                    {
                        _pCurrentKey = &listKey[entryIndex];
                        _listCursor.push_back( container.get( listKey[entryIndex] ) );
                        total = ContainerVisitor::mergeResult( total, visit( entryIndex ) );
                        _listCursor.pop_back();
                    }
                    _pCurrentKey = nullptr;
                    return total;
                }

                // 키는 멤버 이름(글)이다 — XML 의 `key` 속성과 같은 길로 읽는다.
                ContainerReadResult readMapKey( const MutableValueAddress key, const hashed_string& keyTypeName ) override
                {
                    const bool bRead = _pCurrentKey != nullptr && SchemaReadUtil::parseTextValueCoerced( key, keyTypeName, _shape.findBinding( keyTypeName ), *_pCurrentKey, _context );
                    return bRead ? ContainerReadResult::Read : ContainerReadResult::FieldFailed;
                }

                ContainerReadResult readOwnedPointer() override
                {
                    // `{ "타입이름": {...} }` 꼴이 아니면 원소로 읽을 수 없다 - 그 원소만 orphan 으로 남긴다(XML 의 못 읽은 원소와 같다).
                    const JSONValue& element = _listCursor.back();
                    if ( element.isObject() == false )
                        return rejectElement( element );
                    const vector<string> listKey = element.getMemberNames();
                    if ( listKey.size() != 1 )
                        return rejectElement( element );
                    const TypeInfo* pType   = nullptr;
                    void* const     pObject = _context.createOwnedPointer( listKey[0], pType );
                    if ( pObject == nullptr )
                    {
                        // 모르는(만들 수 없는) 타입이다 — 원문을 맡긴다(다음 저장이 그대로 다시 쓴다). 맡을 곳이 없으면 건너뛴다.
                        const expected<string> rawJSON = element.dump();
                        if ( rawJSON.has_value() == false )
                            return ContainerReadResult::FieldFailed; // 원문을 그대로 맡을 수 없다(잘못된 UTF-8) — 바꾼 바이트를 다음 저장에 쓰지 않는다
                        SerializeContext::OpaqueElementView opaque{};
                        opaque._typeName = listKey[0];
                        opaque._format   = SerializeFormat::JSON;
                        opaque._text     = *rawJSON;
                        (void)_context.keepOpaqueElement( opaque ); // 맡지 못하면 건너뛴다
                        return ContainerReadResult::Read;
                    }
                    // 원소 안의 못 읽은 칸은 바깥 orphan 목록으로(XML 과 같다) — 엄격하게 읽으면 칸 하나가 `_listComponent` 칸 전체를 실패로 만든다.
                    // 금지된 필드 · 되돌리지 못한 필드는 ObjectRejected 로 올라간다(칸 실패로 낮추지 않는다).
                    return ContainerVisitor::toElementResult( JSONSerializer::readObject( element.get( listKey[0] ), pObject, *pType, _pOutListOrphan, nullptr, _context ) );
                }

                // 값 구조체 원소는 본문 그대로다(쓰는 쪽이 타입 이름으로 감싸지 않는다). 감싼 원소는 모르는 키 하나로 읽힌다.
                ContainerReadResult readValueObject( const MutableValueAddress value, const hashed_string&, const TypeInfo& typeInfo, ContainerSlot ) override
                {
                    const JSONValue& element = _listCursor.back();
                    if ( element.isObject() == false )
                        return ContainerReadResult::FieldFailed;
                    return ContainerVisitor::toElementResult( JSONSerializer::readObject( element, value.get(), typeInfo, nullptr, nullptr, _context ) );
                }

                ContainerReadResult readScalar( const MutableValueAddress value, const hashed_string& typeName, ContainerSlot ) override
                {
                    return ContainerVisitor::toElementResult( readJSONValue( value, typeName, _shape.findBinding( typeName ), _listCursor.back(), _context ) );
                }

                ContainerReadResult skipElement( size_t ) override { return ContainerReadResult::FieldFailed; }

            private:
                /**
                 * @brief 모양이 틀린 소유 포인터 원소를 알리고 orphan 으로 남깁니다.
                 * @details orphan 목록이 있으면 원소 하나만 거기 남고 Read 다 - 돌려주는 실패가 `_listComponent` 칸 전체를 orphan 으로 만들지 않게 한다.
                 *          엄격 읽기(목록 없음)면 FieldFailed 다.
                 */
                ContainerReadResult rejectElement( const JSONValue& element ) const
                {
                    SW_LOG_WARNING_ID( "Serialization.MalformedOwnedPointerElement", "'%#' has an owned-pointer element that is not a single-key type object - element dropped", _propForOrphan._name.c_str() );
                    if ( _pOutListOrphan == nullptr )
                        return ContainerReadResult::FieldFailed;
                    optional<string> text = JSONSerializerInternal::dumpOrphanText( element, _propForOrphan._name.c_str() );
                    if ( text.has_value() && ObjectReadSession::appendOrphan( *_pOutListOrphan, SchemaOrphanValue::makeUnreadableText( _propForOrphan, _context, std::move( *text ) ) ) == false )
                        return ContainerReadResult::ObjectRejected;
                    return ContainerReadResult::Read;
                }

            private:
                small_vector<JSONValue, 4> _listCursor;
                const string*              _pCurrentKey;
                const SerializeContext&    _context;
                vector<SchemaOrphanValue>* _pOutListOrphan;
                const PropertyInfo&        _propForOrphan;
                NestedContainerInfo        _shape; ///< 맨 바깥 단계의 원소 · 키 묶음(`findBinding`)
            };

            /** @brief @p source 를 @p typeName 값 하나로 읽습니다. 구조체이면 그 객체의 결과(금지된 필드면 ObjectRejected)를 그대로 돌려줍니다. */
            [[nodiscard]] static FieldReadResult readJSONValue( const MutableValueAddress value, const hashed_string& typeName, const ReflectValueBinding* pBinding, const JSONValue& source,
                                                                const SerializeContext& context )
            {
                void* const pValuePointer = value.get();
                if ( pValuePointer == nullptr || source.isValid() == false )
                    return FieldReadResult::FieldFailed;
                // 비밀 칸(설정 파일의 개발 계정 비밀번호)은 문서의 글을 지우는 형식으로 바로 옮긴다.
                const optional<bool> secretRead = source.readSecretField( typeName, pValuePointer );
                if ( secretRead.has_value() )
                    return ContainerVisitor::makeFieldResult( *secretRead );
                // 원문 칸은 글의 따옴표까지 적힌 그대로 받는다. 글 처리기에는 따옴표를 벗은 글이 간다.
                if ( RawJSONText::isRawType( typeName ) )
                {
                    expected<string> rawText = source.dump();
                    if ( rawText.has_value() )
                        static_cast<RawJSONText*>( pValuePointer )->_text = std::move( *rawText );
                    return ContainerVisitor::makeFieldResult( rawText.has_value() );
                }

                const ValueSerializer::ValueCodecs        codecs      = ValueSerializer::findValueCodecs( typeName, pBinding, context );
                const SerializeContext::TextReadFunction* pTextReader = codecs.findTextReader( context );
                if ( pTextReader != nullptr )
                {
                    if ( source.isString() && findBuiltinIndex( codecs, context ) == ReflectBuiltinIndex::kstring )
                    {
                        // JSON 글은 이미 따옴표를 벗은 값이다. 글 처리기에 넘기면 값이 제 따옴표를 가질 때(`"chase"`) 그 한 쌍을 더 벗긴다.
                        string text = source.asString();
                        if ( ValueSerializer::allowsTextField( text ) == false )
                            return FieldReadResult::FieldFailed;
                        *static_cast<string*>( pValuePointer ) = std::move( text );
                        return FieldReadResult::Read;
                    }
                    if ( source.isString() )
                        return ContainerVisitor::makeFieldResult( ( *pTextReader )( pValuePointer, source.asString() ) );
                    const expected<string> text = source.dump();
                    return ContainerVisitor::makeFieldResult( text.has_value() && ( *pTextReader )( pValuePointer, *text ) );
                }

                const EnumInfo* pEnumInfo = codecs.findEnum( context );
                if ( pEnumInfo != nullptr )
                {
                    // 모르는 이름 · 값이면 쓰지 않고 실패한다(XML 과 같다 — `EnumInfo::tryParseText`).
                    int64                 parsedValue{ 0 };
                    const optional<int64> number        = source.isNumber() ? source.read<int64>() : nullopt;
                    const string          text          = source.asString(); // 글이 아닌 값은 덤프한 글이다(정수는 그 수의 글)
                    const bool            bTextOrNumber = source.isString() || number.has_value();
                    if ( bTextOrNumber && pEnumInfo->tryParseText( text, parsedValue ) )
                    {
                        pEnumInfo->writeValueToMemory( pValuePointer, parsedValue );
                        return FieldReadResult::Read;
                    }
                    ValueSerializer::reportUnknownEnumerator( *pEnumInfo, text );
                    return FieldReadResult::FieldFailed;
                }

                if ( const TypeInfo* pStructInfo = codecs.findStructType( context ) )
                {
                    if ( source.isObject() )
                        return JSONSerializer::readObject( source, pValuePointer, *pStructInfo, nullptr, nullptr, context );
                    const expected<string> text = source.dump();
                    return ContainerVisitor::makeFieldResult( text.has_value() && JSONSerializer::deserialize( pValuePointer, *pStructInfo, *text, {}, context ).isRead() );
                }

                if ( source.isString() )
                    return ContainerVisitor::makeFieldResult( SchemaReadUtil::parseTextValueCoerced( value, typeName, pBinding, source.asString(), context ) );
                const expected<string> text = source.dump();
                return ContainerVisitor::makeFieldResult( text.has_value() && SchemaReadUtil::parseTextValueCoerced( value, typeName, pBinding, *text, context ) );
            }
            /** @brief 이 목적이 쓰는 칸을 모두 @p destination(객체)에 씁니다. 차례(기반부터)는 걷기 한 곳(`ReflectPropertyVisitor`)이 정한다 — XML · 바이너리 쓰기와 같은 차례다. */
            static void writeProperties( JSONValue destination, const void* pInstance, const TypeInfo& typeInfo, const SerializeContext& context )
            {
                const ReflectPropertyVisitor propertyVisitor{ ReflectVisitParams{} };
                (void)propertyVisitor.visitProperties( typeInfo, pInstance, [&]( const ReflectVisitConstField& field )
                {
                    if ( PropertySerializer::shouldSerializeProperty( typeInfo, field._property, context ) )
                        writeProperty( destination, field._property._name.view(), field._property, ObjectAddress{ pInstance }, context );
                    return ReflectVisitFlow::Continue;
                } );
            }

            /** @brief 시간 길이 칸의 수 글 @p numberText 를 JSON 수로 @p parent 의 @p keyName 키에 씁니다(`requestTimeout: 1500`). 정수 · 실수 고르기는 XML 과 같은 글 하나가 한다. */
            static void writeKeyUnitNumber( JSONValue parent, string_view keyName, const string& numberText )
            {
                JSONDocument parsed;
                if ( numberText.empty() == false && parsed.tryParse( numberText ) )
                    parent.set( keyName ).assignFrom( parsed.getRoot() );
            }

            /** @brief 원문 칸(`RawJSONText`)의 글을 그 값으로 씁니다. 빈 글은 적지 않은 것이라 키를 쓰지 않는다. JSON 이 아닌 글은 오류를 남기고 쓰지 않는다. */
            static void writeRawJSON( JSONValue parent, string_view keyName, const string& rawText )
            {
                JSONDocument parsed;
                if ( rawText.empty() )
                    return;
                if ( parsed.tryParse( rawText ) )
                    parent.set( keyName ).assignFrom( parsed.getRoot() );
                else
                    SW_LOG_ERROR_ID( "JSONSerializer.RawTextInvalid", "'%#' 의 원문이 JSON 이 아니라 쓰지 않았다", keyName );
            }

            /** @brief 칸 @p prop 하나를 @p parent 의 @p keyName 키에 씁니다. 키 이름은 부르는 쪽의 규칙이다(직렬화기는 칸 이름, `JSONFields` 는 속성 이름). */
            static void writeProperty( JSONValue parent, string_view keyName, const PropertyInfo& prop, const ObjectAddress instance, const SerializeContext& context )
            {
                const ValueAddress propValue{ prop.getRawPointer( instance.get() ) };
                switch ( PropertySerializer::classifyProperty( prop ) )
                {
                    case PropertyFieldCategory::BitField:
                    {
                        parent.set( keyName ).setBool( prop.getValue<bool>( instance.get() ) );
                        break;
                    }
                    case PropertyFieldCategory::Optional:
                    {
                        // optional 은 원소를 칸의 값으로 쓴다. 빈 값은 키를 쓰지 않는다 — 읽기가 없는 키를 빈 값으로 받는다(`applyPropertyDefault`).
                        const ISequenceContainerWrapper* const pOptional = PropertySerializer::findOptional( prop );
                        if ( propValue.get() == nullptr || pOptional->getSize( propValue.get() ) == 0 )
                            break;
                        const ValueAddress element{ pOptional->getElementConst( propValue.get(), 0 ) };
                        if ( prop.getDurationKeyUnit() != 0 )
                            writeKeyUnitNumber( parent, keyName, PropertySerializer::formatKeyUnitDuration( prop, element ) );
                        else
                            writeJSONValue( parent.set( keyName ), element, prop._container._elementTypeName, prop.findElementBinding(), context );
                        break;
                    }
                    case PropertyFieldCategory::Container:
                    {
                        // 프로퍼티 이름 아래에 바로 배열/오브젝트로 쓴다.
                        const NestedContainerInfo& shape = prop._container;
                        ContainerWriter            writer( parent.set( keyName ), context, shape );
                        ContainerVisitor::write( propValue, shape, writer, context );
                        break;
                    }
                    case PropertyFieldCategory::KeyUnitDuration:
                    {
                        writeKeyUnitNumber( parent, keyName, PropertySerializer::formatKeyUnitDuration( prop, instance ) );
                        break;
                    }
                    case PropertyFieldCategory::Value:
                    {
                        if ( RawJSONText::isRawType( prop._typeName ) )
                        {
                            writeRawJSON( parent, keyName, static_cast<const RawJSONText*>( propValue.get() )->_text );
                            break;
                        }
                        writeJSONValue( parent.set( keyName ), propValue, prop._typeName, prop.findValueBinding(), context );
                        break;
                    }
                }
            }

            /** @brief 시간 길이 칸은 칸의 `Units` 로 센 수만 받습니다. */
            [[nodiscard]] static FieldReadResult readKeyUnitNumber( const JSONValue& field, const PropertyInfo& prop, const MutableValueAddress value )
            {
                if ( field.isNumber() == false )
                    return FieldReadResult::FieldFailed;
                const expected<string> numberText = field.dump();
                return ContainerVisitor::makeFieldResult( numberText.has_value() && PropertySerializer::readKeyUnitDuration( prop, value, *numberText ) );
            }

            [[nodiscard]] static FieldReadResult readProperty( const JSONValue& field, const PropertyInfo& prop, const MutableObjectAddress instance, const SerializeContext& context,
                                                               vector<SchemaOrphanValue>* pOutListOrphan = nullptr )
            {
                const MutableValueAddress propValue{ prop.getRawPointer( instance.get() ) };
                switch ( PropertySerializer::classifyProperty( prop ) )
                {
                    case PropertyFieldCategory::BitField:
                    {
                        // 불리언 · 정수 · 불리언 글만 받는다. 그 밖의 것("ture" · 0.5 · 오브젝트 · null)은 실패다.
                        bool bFlag = false;
                        if ( field.isBool() )
                        {
                            bFlag = field.read<bool>() == true;
                        }
                        else if ( field.isNumber() )
                        {
                            const optional<int64> number = field.read<int64>();
                            if ( number.has_value() == false )
                                return FieldReadResult::FieldFailed;
                            bFlag = *number != 0;
                        }
                        else if ( field.isString() == false || StringUtil::tryParseBool( field.asString(), bFlag ) == false )
                        {
                            return FieldReadResult::FieldFailed;
                        }
                        prop.setValue<bool>( instance.get(), bFlag );
                        return FieldReadResult::Read;
                    }
                    case PropertyFieldCategory::Optional:
                    {
                        const ISequenceContainerWrapper* const pOptional = PropertySerializer::findOptional( prop );
                        if ( propValue.get() == nullptr )
                            return FieldReadResult::FieldFailed;
                        pOptional->clear( propValue.get() );
                        if ( field.isNull() )
                            return FieldReadResult::Read; // null 도 빈 값이다
                        pOptional->addDefaultElement( propValue.get() );
                        const MutableValueAddress element{ pOptional->getElement( propValue.get(), 0 ) };
                        if ( prop.getDurationKeyUnit() == 0 )
                            return readJSONValue( element, prop._container._elementTypeName, prop.findElementBinding(), field, context );
                        return readKeyUnitNumber( field, prop, element );
                    }
                    case PropertyFieldCategory::Container:
                    {
                        ContainerReader reader( field, context, pOutListOrphan, prop );
                        return ContainerVisitor::toFieldResult( ContainerVisitor::read( propValue, prop._container, reader, context ) );
                    }
                    case PropertyFieldCategory::KeyUnitDuration:
                    {
                        return readKeyUnitNumber( field, prop, propValue );
                    }
                    case PropertyFieldCategory::Value:
                    {
                        return readJSONValue( propValue, prop._typeName, prop.findValueBinding(), field, context );
                    }
                }
                return FieldReadResult::FieldFailed;
            }
        };

        /** @brief 필수 칸 걷기(`PropertyConstraints::collectMissingRequiredIn`)가 읽는 JSON 원문입니다. 칸은 멤버 하나이고 글 값만 빈 이름 판정을 받는다. */
        struct JSONRequiredSource
        {
            static bool tryGetField( const JSONValue& object, const PropertyInfo& prop, JSONValue& outValue, string& outText, bool& outbText )
            {
                outValue = object.get( prop._name.c_str() );
                outbText = outValue.isValid() && outValue.isString();
                outText  = outbText ? outValue.asString() : string();
                return outValue.isValid();
            }
            static bool hasBody( const JSONValue& value ) { return value.isValid(); }
            static bool isObject( const JSONValue& value ) { return value.isObject(); }
            /** @brief 맵은 객체이고 멤버 이름이 키다(`readMapKey`). 객체가 아니면 적힌 키가 없다. */
            static void collectKeys( const JSONValue& value, vector<string>& outListKey )
            {
                if ( value.isObject() )
                    outListKey = value.getMemberNames();
            }
            /** @brief 소유 포인터 원소(컴포넌트 목록)는 `{ "타입이름": {...} }` 다 — 그 런타임 타입의 칸으로 본다(XML 은 태그 이름, 같은 규칙). */
            template <typename TVisit>
            static void forEachElement( const JSONValue& value, const PropertyInfo& prop, const TVisit& visit )
            {
                if ( value.isArray() == false )
                    return;
                const bool bOwnedPointer = ValueSerializer::isOwnedPointerElementType( prop._container._elementTypeName );
                for ( size_t elementIndex = 0; elementIndex < value.size(); ++elementIndex )
                {
                    const JSONValue element = value.at( elementIndex );
                    if ( element.isObject() == false )
                        continue;
                    const vector<string> listMember = bOwnedPointer ? element.getMemberNames() : vector<string>{};
                    if ( listMember.size() != 1 )
                    {
                        visit( elementIndex, element, nullptr );
                        continue;
                    }
                    const TypeInfo* const pMember = PropertyConstraints::findWrittenType( listMember[0] );
                    const JSONValue       body    = element.get( listMember[0] );
                    if ( pMember != nullptr && body.isObject() )
                        visit( elementIndex, body, pMember );
                }
            }
        };
    } // namespace

    expected<string> JSONSerializer::serialize( const void* pInstance, const TypeInfo& typeInfo, const SerializeWriteParams& params, const SerializeContext& context )
    {
        JSONDocument         doc;
        const expected<void> built = JSONSerializerInternal::writeJSONDocument( doc, pInstance, typeInfo, params, context );
        if ( built.has_value() == false )
            return unexpected( built.error() );
        return JSONSerializerInternal::dumpDocument( doc, typeInfo, JSONSerializerInternal::toDumpIndent( params ) );
    }

    SerializeRead JSONSerializer::deserialize( void* pInstance, const TypeInfo& typeInfo, string_view jsonString, const SerializeReadParams& params,
                                               const SerializeContext& context )
    {
        if ( params.hasVersionHeader() )
        {
            // 절차는 세 형식이 공통이다(`SchemaReadUtil::runPayloadVersionedRead`). 판은 본문 안의 `_schemaVersion` 이다.
            return SchemaReadUtil::runPayloadVersionedRead( MutableObjectAddress{ pInstance }, typeInfo, params,
                                                            SW_DELEGATE_LAMBDA( PayloadSoftReadFunction,
                                                                                [&]( const MutableObjectAddress target, const TypeInfo& targetType, vector<SchemaOrphanValue>& listOrphan, uint32& outVersion )
            {
                return JSONSerializerInternal::readSoft( target.get(), targetType, jsonString, &listOrphan, &outVersion, context );
            } ) );
        }
        if ( params.getStrictness() == ReadStrictness::Soft )
            return { JSONSerializerInternal::readSoft( pInstance, typeInfo, jsonString, params.getOrphanOutput(), nullptr, context ), 0 };
        JSONDocument           document;
        const StrictReadResult read = document.parse( jsonString ) ? JSONSerializerInternal::readStrictRoot( document.getRoot(), pInstance, typeInfo, context )
                                                                   : StrictReadResult( typeInfo, SerializeReadResult::NotParsed, {}, {} );
        return { read.reportResult( params.getSourceName() ), 0 };
    }

    void JSONSerializer::collectMissingRequired( const JSONValue& object, const TypeInfo& typeInfo, vector<string>& outListPath, const string& prefix )
    {
        PropertyConstraints::collectMissingRequiredIn<JSONRequiredSource>( object, typeInfo, outListPath, prefix );
    }

    bool JSONSerializer::saveToFile( const AbsolutePath& absPath, const void* pInstance, const TypeInfo& typeInfo, const SerializeWriteParams& params,
                                     const SerializeContext& context )
    {
        JSONDocument         doc;
        const expected<void> built = JSONSerializerInternal::writeJSONDocument( doc, pInstance, typeInfo, params, context );
        if ( built.has_value() == false )
        {
            SW_LOG_ERROR_ID( "JSONSerializer.NotWritten", "%# was not written: %#", absPath.c_str(), built.error() );
            return false;
        }
        return doc.saveToFile( absPath, JSONSerializerInternal::toDumpIndent( params ) );
    }

    void JSONSerializer::writeObject( JSONValue destination, const void* pInstance, const TypeInfo& typeInfo,
                                      const SerializeContext& context )
    {
        if ( destination.isValid() == false || pInstance == nullptr )
            return;
        destination.setObject();
        JSONSerializerInternal::writeProperties( destination, pInstance, typeInfo, context );
    }

    FieldReadResult JSONSerializer::readObject( JSONValue source, void* pInstance, const TypeInfo& typeInfo,
                                                vector<SchemaOrphanValue>* pOutListOrphan, uint32* pOutVersion,
                                                const SerializeContext& context )
    {
        if ( pInstance == nullptr || source.isObject() == false )
            return FieldReadResult::FieldFailed;

        const PropertyListView listProp = typeInfo.getProperties();
        // 소프트 읽기(orphan 목록이 있음)는 읽지 못한 필드를 orphan 으로 넘기고 이어 읽는다. 그 필드는 읽기 전 값이다(바이너리 · XML 과 같다).
        ObjectReadSession session{ MutableObjectAddress{ pInstance }, typeInfo, context, pOutListOrphan, pOutListOrphan != nullptr };

        if ( pOutVersion != nullptr )
            *pOutVersion = 0;

        for ( const string& keyRaw : source.getMemberNames() )
        {
            const JSONValue field = source.get( keyRaw );
            if ( hashed_string::matchesWrittenName( keyRaw, kSchemaVersionKey ) )
            {
                if ( pOutVersion == nullptr )
                    continue;
                // 판 번호가 부호 없는 정수가 아니면 이관을 고를 수 없다 — 0 판으로 읽지 않고 실패한다(읽기가 값을 알린다).
                const optional<uint32> version = field.read<uint32>();
                if ( version.has_value() == false )
                    return FieldReadResult::ObjectRejected; // 판을 모르면 이관할 수 없다 — 칸 하나가 아니라 객체째 실패다
                *pOutVersion = *version;
                continue;
            }
            // 키는 대소문자를 무시해 맞춘다 — 대소문자만 다른 키(`_Width`)는 그 칸으로 읽고 경고한다(같은 객체에 두 철자가 함께 있으면 파싱이 막는다).
            const optional<uint32> matchedIndex = PropertySerializer::findPropertyIndexByKey( listProp, keyRaw );
            const PropertyInfo*    pMatched     = matchedIndex.has_value() ? &listProp[*matchedIndex] : nullptr;

            if ( pMatched == nullptr || pMatched->_metadata->hasFlag( PropertyMetadataFlag::NoSave ) )
            {
                if ( pOutListOrphan == nullptr )
                {
                    session.markFieldError();
                    continue;
                }
                optional<string> text = JSONSerializerInternal::dumpOrphanText( field, keyRaw );
                if ( text.has_value() && session.keepOrphan( SchemaOrphanValue::makeUnknownName( keyRaw, nullptr, std::move( *text ) ) ) == false )
                    return FieldReadResult::ObjectRejected;
                continue;
            }
            // 저작 파일의 런타임 상태는 로드 오류다. 이 목적이 다루지 않는 그 밖의 필드(옵트인 세이브의 나머지)는 지금 값 그대로 둔다.
            if ( PropertySerializer::isForbiddenInFile( *pMatched, context ) )
            {
                session.rejectForbidden( *pMatched );
                continue;
            }
            if ( PropertySerializer::shouldSerializeProperty( typeInfo, *pMatched, context ) == false )
                continue;

            session.markMatched( *matchedIndex );
            if ( session.beginField( *pMatched ) == false )
                return FieldReadResult::ObjectRejected;
            // 읽다 만 값(원소를 채우다 만 컨테이너, 필드를 채우다 만 구조체)은 세션이 읽기 전 값으로 되돌린다. 안쪽의 금지된 필드 · 되돌리지 못한 필드는 객체째 실패다.
            session.finishField( JSONSerializerInternal::readProperty( field, *pMatched, MutableObjectAddress{ pInstance }, context, pOutListOrphan ), [&]
            {
                optional<string> text = JSONSerializerInternal::dumpOrphanText( field, pMatched->_name.c_str() );
                return text.has_value() == false || session.keepOrphan( SchemaOrphanValue::makeUnreadableText( *pMatched, context, std::move( *text ) ) );
            } );
            if ( session.isRejected() )
                return FieldReadResult::ObjectRejected;
        }

        session.applyDefaultsToUnmatched();

        // 선언된 범위는 어느 쪽이든 읽기 공통 끝에서 본다(바이너리 · XML 과 같다).
        const FieldReadResult result = session.finish();
        if ( result != FieldReadResult::Read )
            return result;
        return PropertyConstraints::isReadAccepted( typeInfo, ObjectAddress{ pInstance }, session.getRestoredValues() ) ? FieldReadResult::Read : FieldReadResult::FieldFailed;
    }

    FieldReadResult JSONSerializer::readField( const JSONValue& field, const PropertyInfo& prop, void* pInstance, const SerializeContext& context )
    {
        return JSONSerializerInternal::readProperty( field, prop, MutableObjectAddress{ pInstance }, context );
    }

    void JSONSerializer::writeField( const JSONValue& parent, string_view keyName, const PropertyInfo& prop, const void* pInstance, const SerializeContext& context )
    {
        JSONSerializerInternal::writeProperty( parent, keyName, prop, ObjectAddress{ pInstance }, context );
    }

    string JSONSerializer::writeNestedText( const void* pInstance, const TypeInfo& typeInfo, const SerializeContext& context )
    {
        JSONDocument doc;
        writeObject( doc.makeObject(), pInstance, typeInfo, context );
        expected<string> text = JSONSerializerInternal::dumpDocument( doc, typeInfo, JSONValue::kCompactIndent );
        if ( text.has_value() )
            return std::move( text ).value();
        // 잘못된 UTF-8 은 U+FFFD 로 바꿔 쓰고(JSONWriter 와 같은 규칙) 오류로 알린다 — 빈 글로 값을 지우지 않고, 조용히 넘기지도 않는다.
        SW_LOG_ERROR_ID( "JSONSerializer.NestedObjectInvalidUTF8", "Nested %# written into a text value has invalid UTF-8 - replaced with U+FFFD: %#", typeInfo._name.c_str(),
                         text.error() );
        return doc.getRoot().describe();
    }
} // namespace sw
