#include "pch.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/ClosestName.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectedInstance.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct XMLFieldsInternal
        {
            /** @brief 공용 머리 이름입니다(`XMLFields::isCommonHeaderName`). 판 · 부모 이름은 그 주인의 상수를 그대로 쓴다. */
            static constexpr string_view kArrCommonHeaderName[] = { AssetXMLFormat::kXMLAttributeName, AssetXMLFormat::kBaseAttribute, "id", "type" };

            /** @brief 칸이 하나인 구조체 원소를 글 하나로 읽습니다. 칸이 둘 이상이면 자식 원소로 적는 목록이라 여기 오지 않습니다(`isElementField`). 이름 칸이 비면 false 입니다. */
            [[nodiscard]] static bool readStructElement( const TypeInfo& elementType, void* pElement, string_view text, const SerializeContext& context )
            {
                SW_ASSERT( elementType.getProperties().size() == 1 && "a struct with several fields is a child element, not text" );
                const PropertyInfo& prop       = elementType.getProperties()[0];
                const string_view   fieldText  = StringUtil::trim( text );
                const bool          bEmptyName = PropertyConstraints::isNameValueType( prop._typeName ) && hashed_string( fieldText ).empty();
                return bEmptyName == false && PropertySerializer::applyPropertyText( prop, MutableObjectAddress{ pElement }, fieldText, context );
            }

            /** @brief 목록 원소 하나를 글 @p text 로 읽습니다. @p pElementType 은 원소가 구조체일 때만 있습니다. */
            [[nodiscard]] static bool readListElement( const PropertyInfo& prop, const TypeInfo* pElementType, void* pElement, string_view text, const SerializeContext& context )
            {
                if ( pElementType != nullptr )
                    return readStructElement( *pElementType, pElement, text, context );
                if ( prop.getDurationKeyUnit() != 0 )
                    return PropertySerializer::readKeyUnitDuration( prop, MutableValueAddress{ pElement }, text );
                if ( ValueSerializer::parseTextValue( MutableValueAddress{ pElement }, prop._container._elementTypeName, text, context, prop.findElementBinding() ) == false )
                    return false;
                // 빈 이름의 철자(`none`)가 이름 목록에 조용히 빈 이름으로 들어가지 않게 한다(`XMLReadUtil::readAttribute` 의 이름 목록과 같은 판정).
                return ReflectBuiltinInfo::findBuiltinIndex( prop._container._elementTypeName, context.getTypeRegistry() ) != ReflectBuiltinIndex::khashed_string ||
                       static_cast<const hashed_string*>( pElement )->empty() == false;
            }

            /**
             * @brief 속성 하나에 이은 낱말을 칸의 목록으로 읽습니다(적은 값으로 바뀐다). 읽지 못한 낱말이 있으면 false 입니다.
             * @details 벡터 원소(`float2` · `int2` …)는 성분 수만큼의 낱말이 원소 하나다(`0,0 1,0`). `;` 는 원소의 끝이라 성분이 모자라거나 남은 채 넘을 수 없다(`0 0; 1 0`). 고정 배열은 칸 수만큼 정확히 적어야 한다.
             */
            [[nodiscard]] static bool readTextList( const PropertyInfo& prop, const ISequenceContainerWrapper& sequence, void* pInstance, string_view text, const SerializeContext& context )
            {
                const hashed_string&                     elementTypeName = prop._container._elementTypeName;
                const TypeInfo* const                    pElementType    = ValueSerializer::findNestedObjectType( elementTypeName, prop.findElementBinding(), context );
                const uint8                              componentCount  = pElementType == nullptr ? prop.getRangeComponentCount( ReflectBuiltinInfo::findBuiltinIndex( elementTypeName, context.getTypeRegistry() ) ) : uint8{ 0 };
                void* const                              pContainer      = prop.getRawPointer( pInstance );
                const size_t                             slotCount       = sequence.isFixedSize() ? sequence.getSize( pContainer ) : 0;
                size_t                                   elementCount    = 0;
                size_t                                   tokenEnd        = 0; // 앞 토큰이 끝난 자리
                uint32                                   pendingCount    = 0; // 아직 원소가 되지 못한 성분 낱말 수
                bool                                     bValid          = true;
                StringBuilder<constant::buffer::kMax256> vectorText;
                sequence.clear( pContainer );
                StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
                {
                    // 토큰은 원문의 조각이다 — 앞 토큰과의 사이에 `;` 가 있으면 원소의 경계를 적은 것이다.
                    const string_view separator = text.substr( tokenEnd, static_cast<size_t>( token.data() - text.data() ) - tokenEnd );
                    bValid                      = bValid && ( pendingCount == 0 || separator.find( ';' ) == string_view::npos );
                    tokenEnd                    = static_cast<size_t>( token.data() - text.data() ) + token.size();
                    string_view elementText     = token;
                    if ( componentCount > 1 )
                    {
                        if ( pendingCount == 0 )
                            vectorText.clear();
                        else
                            vectorText.append( ',' );
                        vectorText.append( token );
                        ++pendingCount;
                        if ( pendingCount < componentCount )
                            return;
                        pendingCount = 0;
                        elementText  = vectorText.view();
                    }
                    bValid = bValid && sequence.appendElement( pContainer, elementCount, SW_DELEGATE_LAMBDA( ElementFillDelegate, [&]( void* pElement ) -> bool
                    { return readListElement( prop, pElementType, pElement, elementText, context ); } ) );
                    ++elementCount;
                } );
                const bool bSlotCountMatches = sequence.isFixedSize() == false || elementCount == slotCount;
                bValid                       = bValid && pendingCount == 0 && bSlotCountMatches;
                // 읽지 못한 낱말의 자리에는 기본값이 남아 있다 — 범위 검사가 그 값을 또 오류로 알리지 않게 비운다.
                if ( bValid == false )
                    sequence.clear( pContainer );
                return bValid;
            }

            /** @brief 내장 값 형식 @p T 의 글을 그 형식의 글 코덱으로 읽습니다(`XMLFields::readValueText`). 실패하면 @p outValue 는 그대로입니다. */
            template <typename T>
            [[nodiscard]] static bool parseBuiltinText( string_view text, T& outValue )
            {
                T          value{};
                const bool bRead = ValueSerializer::parseTextValue( MutableValueAddress{ &value }, ReflectBuiltinInfo::getBuiltinTypeName( ReflectBuiltinOf<T>::kIndex ), StringUtil::trim( text ),
                                                                    SerializeContext::getDefault( SerializePurpose::Authoring ) );
                if ( bRead )
                    outValue = value;
                return bRead;
            }

            /** @brief 칸이 하나뿐인 구조체 값(목록이면 `TagContainer`, 글이면 `LedgerAssetID`)이면 그 형식입니다. 속성 글을 그 한 칸으로 읽는다. */
            [[nodiscard]] static const TypeInfo* findSingleFieldStruct( const PropertyInfo& prop, const SerializeContext& context )
            {
                if ( PropertySerializer::classifyProperty( prop ) != PropertyFieldCategory::Value || prop.hasValueAccessor() )
                    return nullptr;
                const TypeInfo* const pType = ValueSerializer::findNestedObjectType( prop._typeName, prop.findValueBinding(), context );
                return pType != nullptr && pType->getProperties().size() == 1 ? pType : nullptr;
            }

            /** @brief 칸 하나를 속성 글로 읽습니다. 목록 칸은 속성 하나에 낱말을 잇는다(`days="Mon, Tue"`, `times="60, 120"`). */
            [[nodiscard]] static bool readAttributeText( const PropertyInfo& prop, void* pInstance, string_view text, const SerializeContext& context )
            {
                const ISequenceContainerWrapper* const pList = PropertySerializer::findTextList( prop, context );
                if ( pList != nullptr )
                    return readTextList( prop, *pList, pInstance, text, context );
                const TypeInfo* const pStructType = findSingleFieldStruct( prop, context );
                // 직렬화기가 쓰는 구조체 글(JSON 객체)은 칸 수와 상관없이 그대로 읽는다.
                const bool bObjectText = StringUtil::startsWith( StringUtil::trim( text ), "{" );
                if ( pStructType == nullptr || bObjectText )
                    return PropertySerializer::applyPropertyText( prop, MutableObjectAddress{ pInstance }, text, context );
                // 필수 구조체 칸의 빈 글은 값을 준 것이 아니다 — 필수 판정(`isRequiredValueMissing`)은 이름 형식의 빈 글만 본다.
                if ( text.empty() && prop._metadata->hasFlag( PropertyMetadataFlag::Required ) )
                    return false;
                void* const pStruct = prop.getRawPointer( pInstance );
                if ( readAttributeText( pStructType->getProperties()[0], pStruct, text, context ) == false )
                    return false;
                SerializePostReadEntry::apply( pStructType->_fullyQualifiedName.view(), pStruct );
                return true;
            }

            // ------------------------------------------------------------------------------
            // 자식 원소 칸(칸이 둘 이상인 구조체 · 그 목록, `PROPERTY( ChildElement )` · `PROPERTY( XMLForm = Repeated )`)
            // ------------------------------------------------------------------------------

            /**
             * @brief 자식 원소로 적는 칸이면 true 입니다. 칸이 둘 이상인 구조체와 그 목록 · optional 은 표시 없이도 자식 원소입니다(C# `XmlSerializer` · 언리얼 T3D 처럼 이름 붙은 값의 묶음은 원소다).
             * @details 값 하나로 적을 수 있는 것(글 처리기가 있는 형식 · 열거 · 칸이 하나인 구조체 · 글과 수의 목록)은 속성이고, 그것을 원소로 적을 때만 `ChildElement` · `ItemElement` 를 단다.
             */
            static bool isElementField( const PropertyInfo& prop, const SerializeContext& context )
            {
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::ChildElement | PropertyMetadataFlag::RepeatedElement ) || prop._metadata->_itemElement.empty() == false )
                    return true;
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::ExtraAttributes | PropertyMetadataFlag::ElementText | PropertyMetadataFlag::NoSave ) || prop.hasValueAccessor() )
                    return false;
                const bool bSequence = prop.findFlatSequence() != nullptr;
                if ( prop._bIsContainer == SW_TRUE && bSequence == false )
                    return false; // 맵 · 중첩 컨테이너는 줄이 없다
                const TypeInfo* const pType =
                    bSequence ? ValueSerializer::findNestedObjectType( prop._container._elementTypeName, prop.findElementBinding(), context ) : ValueSerializer::findNestedObjectType( prop._typeName, prop.findValueBinding(), context );
                if ( pType == nullptr )
                    return false;
                // 이름을 데이터가 정하는 목록 하나만 든 구조체(능력치 `StatBlock`)는 속성의 묶음이고, 되풀이하는 목록 하나만 든 구조체는 원소의 묶음이다.
                const PropertyListView listProperty = pType->getProperties();
                return listProperty.size() > 1 || ( listProperty.size() == 1 && listProperty[0]._metadata->hasFlag( PropertyMetadataFlag::ExtraAttributes | PropertyMetadataFlag::RepeatedElement ) );
            }

            /**
             * @brief 이름 없는 되풀이 목록(`PROPERTY( XMLForm = Repeated )`) 하나만 든 구조체의 값 칸(아이템 묶음 `ItemStackList`)이면 그 구조체 형식입니다. 아니면 nullptr 입니다.
             * @details 줄 이름을 목록이 적지 않았으니 구조체를 든 칸의 이름이 줄 이름이다 — 감싼 원소 없이 부모 바로 아래 되풀이한다(`<In …/><In …/>`). 목록이 `Name` 을 적었으면 감싼 원소 안의 줄이다(`<Parry><Window/></Parry>`).
             */
            [[nodiscard]] static const TypeInfo* findRowListStruct( const PropertyInfo& prop, const SerializeContext& context )
            {
                const TypeInfo* const pType = findSingleFieldStruct( prop, context );
                if ( pType == nullptr )
                    return nullptr;
                const PropertyInfo& list = pType->getProperties()[0];
                return list._metadata->hasFlag( PropertyMetadataFlag::RepeatedElement ) && list._bExactName == SW_FALSE ? pType : nullptr;
            }

            /** @brief 범위를 줄마다 이미 본 자식 원소 칸이면 true 입니다. 길이 상한(`MaxCount`)이 있는 목록과 글 · 수 줄은 칸에서 본다. */
            static bool isRangeCheckedByRows( const PropertyInfo& prop, const SerializeContext& context )
            {
                return prop._metadata->_maxCount == 0 &&
                       ( prop._bIsContainer == SW_FALSE || ValueSerializer::findNestedObjectType( prop._container._elementTypeName, prop.findElementBinding(), context ) != nullptr );
            }

            /** @brief 원소 @p node 의 자식 원소가 모두 @p typeInfo 의 자식 원소 칸 이름이거나 @p pfnOtherChild 가 받는 이름인지 봅니다. 모르는 자식은 하나마다 오류(`Xml.UnknownElement`)이고 false 입니다. */
            [[nodiscard]] static bool hasOnlyKnownChildren( const XMLNode& node, const TypeInfo& typeInfo, const SerializeContext& serializeContext, ValidationContext& context,
                                                            XMLFields::AcceptAttributeFunction pfnOtherChild )
            {
                const auto isChildField = [&typeInfo, &serializeContext]( const utf8* pName )
                { return ContainerUtil::containsIf( typeInfo.getProperties(), [pName, &serializeContext]( const PropertyInfo& prop )
                  { return hashed_string::matchesWrittenName( pName, XMLFields::getAttributeName( prop ) ) && isElementField( prop, serializeContext ); } ); };
                bool bKnown = true;
                for ( const XMLNode child : node.children() )
                {
                    // 이름 없는 `findChild` 는 글 · 주석 노드도 준다. 원소의 글 내용(`<Pack>a.pack</Pack>`)은 자식 원소가 아니다.
                    const bool bOtherReader = child.isElement() == false || ( pfnOtherChild != nullptr && pfnOtherChild( child.getName() ) );
                    if ( bOtherReader || isChildField( child.getName() ) )
                        continue;
                    ClosestName closest( child.getName() );
                    for ( const PropertyInfo& prop : typeInfo.getProperties() )
                    {
                        if ( isElementField( prop, serializeContext ) )
                            closest.consider( XMLFields::getAttributeName( prop ) );
                    }
                    context.addError( "Xml.UnknownElement", "<%#> has unknown element <%#>%#", node.getName(), child.getName(), closest.makeHint() );
                    bKnown = false;
                }
                return bKnown;
            }

            /** @brief 속성 · 자식 원소 · 글 가운데 하나라도 적은 원소이면 true 입니다. */
            static bool isFilledElement( const XMLNode& node )
            {
                bool bFilled = node.getFirstAttribute().isValid() || StringUtil::trim( node.getText() ).empty() == false;
                for ( const XMLNode child : node.children() )
                {
                    bFilled = bFilled || child.isElement();
                }
                return bFilled;
            }

            /** @brief 감싼 목록 칸의 줄 이름입니다(`PROPERTY( ItemElement )`, 적지 않으면 `item`). */
            static const utf8* getRowName( const PropertyInfo& prop )
            {
                const string& itemElement = prop._metadata->_itemElement;
                return itemElement.empty() ? kXMLItemTag : itemElement.c_str();
            }

            /** @brief 칸이 하나뿐인 구조체의 그 칸입니다 — 원소가 글만 적으면(`<Frame>0.1,0.2</Frame>`) 그 글이 이 칸의 값이다. 그 칸이 자식 원소이거나 열린 이름 목록이면 nullptr 이다. */
            static const PropertyInfo* findTextField( const TypeInfo& typeInfo, const SerializeContext& context )
            {
                const PropertyListView listProperty = typeInfo.getProperties();
                if ( listProperty.size() != 1 || listProperty[0]._metadata->hasFlag( PropertyMetadataFlag::ExtraAttributes ) )
                    return nullptr;
                return isElementField( listProperty[0], context ) ? nullptr : &listProperty[0];
            }

            /** @brief 범위 위반 글 @p listRangeError 를 원소 @p pElement 의 오류로 적습니다. 위반이 없으면 true 입니다. */
            [[nodiscard]] static bool reportRangeErrors( const vector<string>& listRangeError, const TypeInfo& typeInfo, const utf8* pElement, ValidationContext& context )
            {
                for ( const string& rangeError : listRangeError )
                {
                    // 바이너리 · JSON 의 읽기 공통 끝과 같은 id 로도 적는다(범위 밖 값은 형식마다 같은 id 로 찾는다).
                    context.addError( "Serialization.ValueOutOfRange", "%#: %# - the read fails", typeInfo._fullyQualifiedName.c_str(), rangeError.c_str() );
                    context.addError( "XMLFields.ValueOutOfRange", "<%#> %#", pElement, rangeError.c_str() );
                }
                return listRangeError.empty();
            }

            /** @brief 읽기 검사(`REFLECT( ReadValidate )`)를 돌려 문제를 원소 @p pElement 의 오류로 적습니다. 문제가 없으면 true 입니다. */
            [[nodiscard]] static bool reportReadCheck( const TypeInfo& typeInfo, const void* pInstance, const utf8* pElement, const SerializeContext& serializeContext, ValidationContext& context )
            {
                const ValidationContext readCheck = ReflectionValidation::validateRead( typeInfo, pInstance, serializeContext.getTypeRegistry() );
                for ( const ValidationIssue& issue : readCheck.getIssues() )
                {
                    context.addError( "XMLFields.ReadCheckFailed", "<%#> %#", pElement, issue._message.c_str() );
                }
                return readCheck.getIssues().empty();
            }

            /** @brief 원소 하나를 구조체 하나로 읽습니다. @p pDefaults 가 nullptr 이면 적지 않은 칸은 지금 값이다. 받는 자식이 없는 형식이면 모든 자식 원소가 오류다. */
            [[nodiscard]] static bool readElementStruct( const XMLNode& node, void* pStruct, const void* pDefaults, const TypeInfo& typeInfo, const SerializeContext& serializeContext, ValidationContext& context )
            {
                const string_view         text       = StringUtil::trim( node.getText() );
                const PropertyInfo* const pTextField = text.empty() || node.getFirstAttribute().isValid() ? nullptr : findTextField( typeInfo, serializeContext );
                bool                      bRead      = false;
                if ( pTextField != nullptr )
                {
                    bRead = readAttributeText( *pTextField, pStruct, text, serializeContext );
                    if ( bRead == false )
                        context.addError( "XMLFields.ValueUnreadable", "<%#>%#</%#> cannot be read as %#", node.getName(), text, node.getName(), typeInfo._name.c_str() );
                    // 글로 적은 값도 속성으로 적은 값과 같은 검사를 받는다.
                    vector<string> listRangeError;
                    PropertyConstraints::collectPropertyRangeErrors( *pTextField, ObjectAddress{ pStruct }, string(), listRangeError );
                    bRead = reportRangeErrors( listRangeError, typeInfo, node.getName(), context ) && bRead;
                    bRead = reportReadCheck( typeInfo, pStruct, node.getName(), serializeContext, context ) && bRead;
                    if ( bRead )
                        SerializePostReadEntry::apply( typeInfo._fullyQualifiedName.view(), pStruct );
                }
                else
                {
                    const bool bTextUnread = text.empty() == false && ContainerUtil::containsIf( typeInfo.getProperties(), []( const PropertyInfo& prop )
                    { return prop._metadata->hasFlag( PropertyMetadataFlag::ElementText ); } ) == false;
                    if ( bTextUnread )
                        context.addError( "XMLFields.ValueUnreadable", "<%#>%#</%#> has text that no field of %# reads", node.getName(), text, node.getName(), typeInfo._name.c_str() );
                    bRead = pDefaults != nullptr ? XMLFields::readProperties( node, pStruct, pDefaults, typeInfo, context ) : XMLFields::overlayProperties( node, pStruct, typeInfo, context );
                    bRead = bRead && bTextUnread == false;
                }
                return bRead;
            }

            /** @brief 목록 칸의 줄 하나(@p _row)를 새 원소에 읽는 채우기입니다(`ISequenceContainerWrapper::appendElement`). 읽는 데 드는 값이 델리게이트 버퍼보다 커 구조체로 둔다. */
            struct ElementRowReader
            {
                const XMLNode&          _row;
                const PropertyInfo&     _prop;
                const SerializeContext& _serializeContext;
                ValidationContext&      _context;
                const TypeInfo*         _pElementType;
                const utf8*             _pRowName;
                bool                    _bFilled; ///< 채우기를 부르지 않고 지면 담을 자리가 없는 줄이다(고정 배열 · 링)

                [[nodiscard]] bool fillElement( void* pElement )
                {
                    _bFilled = true;
                    if ( _pElementType != nullptr )
                        return readElementStruct( _row, pElement, nullptr, *_pElementType, _serializeContext, _context );
                    const string_view text = StringUtil::trim( _row.getText() );
                    // 빈 줄은 값을 적다 만 것이다. 글 줄에 속성을 적으면 아무도 읽지 않는다.
                    const bool bPlainText = text.empty() == false && _row.getFirstAttribute().isValid() == false;
                    if ( bPlainText && readListElement( _prop, nullptr, pElement, text, _serializeContext ) )
                        return true;
                    _context.addError( "XMLFields.ValueUnreadable", "<%#>%#</%#> cannot be read as %#", _pRowName, text, _pRowName, _prop._container._elementTypeName.c_str() );
                    return false;
                }
            };

            /** @brief 목록 원소 @p pElement 의 열쇠 칸 @p keyProp 을 견줄 글입니다. 이름 형식은 대소문자를 가리지 않으므로 접고, 빈 이름(적지 않은 열쇠)은 빈 글이다. */
            [[nodiscard]] static string makeRowKey( const PropertyInfo& keyProp, const void* pElement, const SerializeContext& context )
            {
                const string text = PropertySerializer::formatPropertyText( keyProp, ObjectAddress{ pElement }, context );
                if ( PropertyConstraints::isNameValueType( keyProp._typeName ) == false )
                    return text;
                return hashed_string( text ).empty() ? string{} : StringUtil::toLower( string_view{ text } );
            }

            /**
             * @brief @p parent 아래 이름이 @p pRowName 인 원소마다 목록 칸의 원소 하나를 읽습니다(적은 줄로 바뀐다). 읽지 못한 줄도 자리는 남긴다 — 순번이 파일과 같아야 오류를 찾는다.
             * @details 원소 형식이 열쇠 칸(`PROPERTY( InheritKey )`)을 두었으면 앞줄과 열쇠가 같은 줄은 오류다 — 열쇠로 찾는 쪽은 앞줄만 보아 뒷줄이 조용히 버려진다. 적지 않은 열쇠는 `Required` 가 본다.
             */
            [[nodiscard]] static bool readElementRows( const XMLNode& parent, const utf8* pRowName, const PropertyInfo& prop, const ISequenceContainerWrapper& sequence, void* pInstance,
                                                       const SerializeContext& serializeContext, ValidationContext& context )
            {
                const TypeInfo* const pElementType = ValueSerializer::findNestedObjectType( prop._container._elementTypeName, prop.findElementBinding(), serializeContext );
                const PropertyInfo*   pKeyProp     = pElementType != nullptr ? PropertySerializer::findListKey( *pElementType ) : nullptr;
                void* const           pContainer   = prop.getRawPointer( pInstance );
                size_t                rowIndex     = 0;
                bool                  bOk          = true;
                unordered_set<string> uniqueKey;
                sequence.clear( pContainer );
                for ( const XMLNode row : parent.children( pRowName ) )
                {
                    ElementRowReader reader{ row, prop, serializeContext, context, pElementType, pRowName, false };
                    const bool       bRead = sequence.appendElement( pContainer, rowIndex, SW_DELEGATE_METHOD( ElementFillDelegate, &ElementRowReader::fillElement, &reader ) );
                    if ( reader._bFilled == false )
                        context.addError( "XMLFields.TooManyElements", "<%#> has more <%#> than %# holds", parent.getName(), pRowName, prop._name.c_str() );
                    const string key       = pKeyProp != nullptr && bRead ? makeRowKey( *pKeyProp, sequence.getElementConst( pContainer, rowIndex ), serializeContext ) : string{};
                    const bool   bRepeated = key.empty() == false && uniqueKey.insert( key ).second == false;
                    if ( bRepeated )
                        context.addError( "XMLFields.RepeatedKey", "<%#> has <%# %#=\"%#\"> more than once", parent.getName(), pRowName, XMLFields::getAttributeName( *pKeyProp ), key );
                    bOk = bRead && bRepeated == false && bOk;
                    ++rowIndex;
                }
                return bOk;
            }

            /** @brief 목록 하나만 든 구조체 칸 @p prop(형식 @p listStruct, `findRowListStruct`)을 @p parent 아래 @p pRowName 원소들에서 읽습니다. 구조체의 읽기 끝(범위 · 읽기 검사 · 읽은 뒤 처리)은 원소 하나를 읽을 때와 같다. */
            [[nodiscard]] static bool readRowListStruct( const XMLNode& parent, const utf8* pRowName, const PropertyInfo& prop, const TypeInfo& listStruct, void* pInstance, const SerializeContext& serializeContext,
                                                         ValidationContext& context )
            {
                const PropertyInfo& list    = listStruct.getProperties()[0];
                void* const         pStruct = prop.getRawPointer( pInstance );
                bool                bRead   = readElementRows( parent, pRowName, list, *list.findFlatSequence(), pStruct, serializeContext, context );
                vector<string>      listRangeError;
                if ( isRangeCheckedByRows( list, serializeContext ) == false )
                    PropertyConstraints::collectPropertyRangeErrors( list, ObjectAddress{ pStruct }, string(), listRangeError );
                bRead = reportRangeErrors( listRangeError, listStruct, pRowName, context ) && bRead;
                bRead = reportReadCheck( listStruct, pStruct, pRowName, serializeContext, context ) && bRead;
                if ( bRead )
                    SerializePostReadEntry::apply( listStruct._fullyQualifiedName.view(), pStruct );
                return bRead;
            }

            /**
             * @brief 자식 원소 칸 하나를 원소 @p node 에서 읽습니다. @p outbWritten 은 그 칸을 적었는지입니다.
             * @details 빈 단일 원소(`<source/>`)는 안 적은 것이다 — 부모와의 차이 파일이 물려받은 원소를 그렇게 비운다(`DataInheritance`). 감싼 목록은 비어 있어도 적은 것이다(빈 목록).
             */
            [[nodiscard]] static bool readElementField( const XMLNode& node, const PropertyInfo& prop, const string& name, void* pInstance, const void* pDefaults, const SerializeContext& serializeContext,
                                                        ValidationContext& context, bool& outbWritten )
            {
                const ISequenceContainerWrapper* const pSequence = prop.findFlatSequence();
                const bool                             bList     = pSequence != nullptr && pSequence->isOptional() == false;
                const XMLNode                          child     = node.findChild( name.c_str() );
                outbWritten                                      = child.isValid();
                if ( outbWritten == false )
                    return true;
                if ( pSequence != nullptr && prop._metadata->hasFlag( PropertyMetadataFlag::RepeatedElement ) )
                    return readElementRows( node, name.c_str(), prop, *pSequence, pInstance, serializeContext, context );
                if ( const TypeInfo* const pListStruct = findRowListStruct( prop, serializeContext ) )
                    return readRowListStruct( node, name.c_str(), prop, *pListStruct, pInstance, serializeContext, context );
                if ( node.reportRepeatedChild( name.c_str(), context ) == false )
                    return false;
                if ( bList )
                {
                    const utf8* const pRowName = getRowName( prop );
                    const bool        bKnown   = child.reportUnknownChildren( { &pRowName, 1 }, context );
                    return readElementRows( child, pRowName, prop, *pSequence, pInstance, serializeContext, context ) && bKnown;
                }
                outbWritten = isFilledElement( child );
                if ( outbWritten == false )
                    return true;
                const bool            bOptional = pSequence != nullptr;
                const TypeInfo* const pType     = ValueSerializer::findNestedObjectType( bOptional ? prop._container._elementTypeName : prop._typeName, bOptional ? prop.findElementBinding() : prop.findValueBinding(), serializeContext );
                void*                 pStruct   = prop.getRawPointer( pInstance );
                SW_ASSERT( pType != nullptr && "a child element field needs a reflected struct, an optional of one, or a list" );
                if ( pType == nullptr || pStruct == nullptr )
                    return false;
                const void* pStructDefaults = pDefaults != nullptr ? prop.getRawPointer( pDefaults ) : nullptr;
                if ( bOptional )
                {
                    if ( pDefaults != nullptr )
                        pSequence->clear( pStruct );
                    pSequence->addDefaultElement( pStruct ); // 이미 값이 있으면(덮어쓰기 읽기) 그대로다
                    pStruct         = pSequence->getElement( pStruct, 0 );
                    pStructDefaults = nullptr;
                }
                return readElementStruct( child, pStruct, pStructDefaults, *pType, serializeContext, context );
            }

            /** @brief 목록 칸을 속성 글 하나로 씁니다(`readTextList` 의 짝). 구조체 원소는 하나뿐인 칸의 글이다. */
            [[nodiscard]] static string formatTextList( const PropertyInfo& prop, const ISequenceContainerWrapper& sequence, const void* pInstance, const SerializeContext& context )
            {
                const TypeInfo* const pElementType = ValueSerializer::findNestedObjectType( prop._container._elementTypeName, prop.findElementBinding(), context );
                const void* const     pContainer   = prop.getRawPointer( pInstance );
                const size_t          elementCount = sequence.getSize( pContainer );
                string                text;
                for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
                {
                    if ( elementIndex != 0 )
                        text.append( "; " );
                    const void* const pElement = sequence.getElementConst( pContainer, elementIndex );
                    SW_ASSERT( ( pElementType == nullptr || pElementType->getProperties().size() == 1 ) && "a struct with several fields is a child element, not text" );
                    text.append( pElementType == nullptr ? formatListElement( prop, pElement, context ) : PropertySerializer::formatPropertyText( pElementType->getProperties()[0], ObjectAddress{ pElement }, context ) );
                }
                return text;
            }

            /** @brief 구조체가 아닌 목록 원소 하나의 글입니다(`readListElement` 의 짝). */
            [[nodiscard]] static string formatListElement( const PropertyInfo& prop, const void* pElement, const SerializeContext& context )
            {
                return prop.getDurationKeyUnit() != 0 ? PropertySerializer::formatKeyUnitDuration( prop, ValueAddress{ pElement } )
                                                      : ValueSerializer::formatValueText( ValueAddress{ pElement }, prop._container._elementTypeName, context, prop.findElementBinding() );
            }

            /** @brief 목록 칸의 원소마다 @p parent 아래 `<줄 이름>` 하나를 씁니다(`readElementRows` 의 짝). @p bOmitDefaults 면 원소 구조체의 기본값과 같은 칸은 쓰지 않습니다. */
            static void writeElementRows( const XMLNode& parent, const utf8* pRowName, const PropertyInfo& prop, const ISequenceContainerWrapper& sequence, const void* pInstance, const bool bOmitDefaults,
                                          const SerializeContext& context )
            {
                const TypeInfo* const   pElementType = ValueSerializer::findNestedObjectType( prop._container._elementTypeName, prop.findElementBinding(), context );
                const PropertyInfo*     pTextField   = pElementType != nullptr ? findTextField( *pElementType, context ) : nullptr;
                const void* const       pContainer   = prop.getRawPointer( pInstance );
                const size_t            elementCount = sequence.getSize( pContainer );
                const ReflectedInstance defaults     = pElementType != nullptr && bOmitDefaults ? ReflectedInstance::create( *pElementType ) : ReflectedInstance{};
                // 값 하나인 칸은 이름 붙은 속성이 읽기 쉽다. 목록 하나인 줄만 글로 쓴다(`<Frame>0.1; 0.2</Frame>`).
                const ISequenceContainerWrapper* const pTextList = pTextField != nullptr ? PropertySerializer::findTextList( *pTextField, context ) : nullptr;
                for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
                {
                    const XMLNode     row      = parent.appendChild( pRowName );
                    const void* const pElement = sequence.getElementConst( pContainer, elementIndex );
                    if ( pElementType == nullptr )
                        row.setValue( string_view{ formatListElement( prop, pElement, context ) } );
                    else if ( pTextList != nullptr )
                        row.setValue( string_view{ formatTextList( *pTextField, *pTextList, pElement, context ) } );
                    else
                        XMLFields::writeProperties( row, pElement, defaults.get(), *pElementType );
                }
            }

            /** @brief 자식 원소 칸 하나를 씁니다(`readElementField` 의 짝). @p pDefaults 와 같은 칸은 필수가 아니면 쓰지 않고, nullptr 이면 빈 목록도 쓴다. */
            static void writeElementField( const XMLNode& node, const PropertyInfo& prop, const void* pInstance, const void* pDefaults, const SerializeContext& context )
            {
                const string                           name      = XMLFields::getAttributeName( prop );
                const ISequenceContainerWrapper* const pSequence = prop.findFlatSequence();
                const void*                            pStruct   = prop.getRawPointer( pInstance );
                const bool                             bRequired = prop._metadata->hasFlag( PropertyMetadataFlag::Required );
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::RepeatedElement ) )
                {
                    writeElementRows( node, name.c_str(), prop, *pSequence, pInstance, pDefaults != nullptr, context );
                    return;
                }
                if ( const TypeInfo* const pListStruct = findRowListStruct( prop, context ) )
                {
                    const PropertyInfo& list = pListStruct->getProperties()[0];
                    writeElementRows( node, name.c_str(), list, *list.findFlatSequence(), pStruct, pDefaults != nullptr, context );
                    return;
                }
                if ( pSequence != nullptr && pSequence->isOptional() == false )
                {
                    const bool bDefault = pDefaults != nullptr && bRequired == false && PropertySerializer::isPropertyValueEqual( prop, ObjectAddress{ pInstance }, ObjectAddress{ pDefaults }, context );
                    if ( bDefault == false )
                        writeElementRows( node.appendChild( name.c_str() ), getRowName( prop ), prop, *pSequence, pInstance, pDefaults != nullptr, context );
                    return;
                }
                const bool bOptional = pSequence != nullptr;
                if ( bOptional && pSequence->getSize( pStruct ) == 0 )
                    return;
                const TypeInfo* const pType = ValueSerializer::findNestedObjectType( bOptional ? prop._container._elementTypeName : prop._typeName, bOptional ? prop.findElementBinding() : prop.findValueBinding(), context );
                SW_ASSERT( pType != nullptr && "a child element field needs a reflected struct, an optional of one, or a list" );
                if ( pType == nullptr )
                    return;
                const void*       pStructDefaults = pDefaults != nullptr ? prop.getRawPointer( pDefaults ) : nullptr;
                ReflectedInstance elementDefaults;
                if ( bOptional )
                {
                    pStruct         = pSequence->getElementConst( pStruct, 0 );
                    elementDefaults = pDefaults != nullptr ? ReflectedInstance::create( *pType ) : ReflectedInstance{};
                    pStructDefaults = elementDefaults.get();
                }
                const XMLNode child = node.appendChild( name.c_str() );
                XMLFields::writeProperties( child, pStruct, pStructDefaults, *pType );
                if ( isFilledElement( child ) )
                    return;
                // 빈 원소는 "안 적음" 으로 읽힌다 — 값이 있다는 것이 뜻인 칸은 기본값도 적는다.
                if ( bOptional || bRequired )
                    XMLFields::writeProperties( child, pStruct, nullptr, *pType );
                else
                    (void)node.removeChild( child );
            }

            /** @brief 열린 이름 목록 칸(`ExtraAttributeList`)의 원소 형식입니다 — 첫 칸이 이름, 둘째 칸이 값이다. 그 꼴이 아니면 단언이고 nullptr 입니다. */
            [[nodiscard]] static const TypeInfo* findNamedValueType( const PropertyInfo& prop, const SerializeContext& context )
            {
                const TypeInfo* const pElementType = prop.findFlatSequence() != nullptr ? ValueSerializer::findNestedObjectType( prop._container._elementTypeName, prop.findElementBinding(), context ) : nullptr;
                const bool            bNamedValue  = pElementType != nullptr && pElementType->getProperties().size() >= 2;
                SW_ASSERT( bNamedValue && "ExtraAttributeList needs struct entries (name, value)" );
                return bNamedValue ? pElementType : nullptr;
            }

            /** @brief 열린 이름 목록 칸의 원소마다 속성 하나를 씁니다(`XMLFields::appendExtraAttribute` 의 짝). */
            static void writeExtraAttributes( const XMLNode& node, const PropertyInfo& prop, const void* pInstance, const SerializeContext& context )
            {
                const TypeInfo* const pElementType = findNamedValueType( prop, context );
                if ( pElementType == nullptr )
                    return;
                const ISequenceContainerWrapper& sequence     = *prop.findFlatSequence();
                const PropertyListView           listProperty = pElementType->getProperties();
                const void* const                pContainer   = prop.getRawPointer( pInstance );
                const size_t                     elementCount = sequence.getSize( pContainer );
                for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
                {
                    const ObjectAddress element{ sequence.getElementConst( pContainer, elementIndex ) };
                    const string        name = PropertySerializer::formatPropertyText( listProperty[0], element, context );
                    const string        text = PropertySerializer::formatPropertyText( listProperty[1], element, context );
                    node.setAttribute( name.c_str(), string_view{ text } );
                }
            }

            /**
             * @brief 본문 칸(`PROPERTY( XMLForm = Text )`)을 원소의 글로 씁니다(본문 읽기의 짝). @p pDefaults 와 같은 칸은 필수가 아니면 쓰지 않는다.
             * @details 빈 글도 쓰지 않는다 — 줄을 나눠 적는 큰 목록(타일맵 셀)은 쓰는 쪽이 본문을 먼저 적고 이 칸을 비워 둔다.
             */
            static void writeElementText( const XMLNode& node, const PropertyInfo& prop, const void* pInstance, const void* pDefaults, const SerializeContext& context )
            {
                // 글로 견준다 — 속성 칸의 기본값 생략(`writeProperties`)과 같은 판정이다.
                const ISequenceContainerWrapper* const pList  = PropertySerializer::findTextList( prop, context );
                const auto                             format = [&]( const void* pObject )
                { return pList != nullptr ? formatTextList( prop, *pList, pObject, context ) : PropertySerializer::formatPropertyText( prop, ObjectAddress{ pObject }, context ); };
                const string text         = format( pInstance );
                const bool   bOmitDefault = pDefaults != nullptr && prop._metadata->hasFlag( PropertyMetadataFlag::Required ) == false;
                const bool   bDefault     = bOmitDefault && text == format( pDefaults );
                if ( text.empty() || bDefault )
                    return;
                node.setValue( string_view{ text } );
            }
        };
    } // namespace

    bool PropertyWrittenSet::isWritten( const void* pInstance, const TypeInfo& typeInfo, const void* pField ) const
    {
        const PropertyListView listProperty = typeInfo.getProperties();
        for ( size_t propIndex = 0; propIndex < listProperty.size() && propIndex < _listWritten.size(); ++propIndex )
        {
            if ( listProperty[propIndex].getRawPointer( pInstance ) == pField )
                return _listWritten[propIndex] != 0;
        }
        SW_ASSERT( false && "PropertyWrittenSet::isWritten: the field is not a PROPERTY of the type that was read" );
        return false;
    }

    string XMLFields::getAttributeName( const PropertyInfo& prop )
    {
        return prop.getAttributeName();
    }

    bool XMLFields::appendExtraAttribute( const PropertyInfo& prop, void* pInstance, size_t elementIndex, string_view name, string_view value )
    {
        const SerializeContext& context      = SerializeContext::getDefault( SerializePurpose::Authoring );
        const TypeInfo* const   pElementType = XMLFieldsInternal::findNamedValueType( prop, context );
        if ( pElementType == nullptr )
            return false;
        const ISequenceContainerWrapper* const pSequence  = prop.findFlatSequence();
        void* const                            pContainer = prop.getRawPointer( pInstance );
        if ( elementIndex == 0 )
            pSequence->clear( pContainer );
        const bool bAppended = pSequence->appendElement( pContainer, elementIndex, SW_DELEGATE_LAMBDA( ElementFillDelegate, [&]( void* pElement ) -> bool
        {
            const PropertyListView listProperty = pElementType->getProperties();
            if ( PropertySerializer::applyPropertyText( listProperty[0], MutableObjectAddress{ pElement }, name, context ) == false )
                return false;
            return PropertySerializer::applyPropertyText( listProperty[1], MutableObjectAddress{ pElement }, value, context );
        } ) );
        // 못 읽은 원소는 기본값인 채 끝에 남는다 — 범위 검사 · 쓰는 쪽이 그 값을 데이터로 보지 않게 뺀다.
        if ( bAppended == false && elementIndex < pSequence->getSize( pContainer ) )
            (void)pSequence->removeAt( pContainer, elementIndex );
        return bAppended;
    }

    bool XMLFields::readValueText( string_view text, float32& outValue )
    {
        return XMLFieldsInternal::parseBuiltinText( text, outValue );
    }

    bool XMLFields::readValueText( string_view text, bool& outValue )
    {
        return XMLFieldsInternal::parseBuiltinText( text, outValue );
    }

    bool XMLFields::readValueText( string_view text, float3& outValue )
    {
        return XMLFieldsInternal::parseBuiltinText( text, outValue );
    }

    bool XMLFields::readValueText( string_view text, hashed_string& outValue )
    {
        hashed_string name;
        if ( XMLFieldsInternal::parseBuiltinText( text, name ) == false || name.empty() )
            return false;
        outValue = name;
        return true;
    }

    bool XMLFields::readNamedTexts( string_view elementName, const vector<NamedText>& listText, void* pInstance, const TypeInfo& typeInfo, ValidationContext& context )
    {
        // 이름 · 글 쌍은 원소 하나의 속성과 같은 꼴이다 — 속성 읽기 하나가 모르는 이름 · 필수 · 범위를 본다(같은 규칙을 두 벌 두지 않는다).
        XMLDocument   document;
        const XMLNode node = document.appendRoot( string( elementName ).c_str() );
        for ( const NamedText& text : listText )
        {
            node.setAttribute( text._name.c_str(), string_view{ text._value } );
        }
        return readAttributes( node, pInstance, nullptr, typeInfo, context, nullptr, nullptr );
    }

    bool XMLFields::isCommonHeaderName( string_view name )
    {
        return ContainerUtil::containsIf( XMLFieldsInternal::kArrCommonHeaderName, [name]( string_view header )
        { return hashed_string::matchesWrittenName( name, header ); } );
    }

    bool XMLFields::isFieldName( const TypeInfo& typeInfo, const utf8* pName )
    {
        const string_view name{ pName != nullptr ? pName : "" };
        return ContainerUtil::containsIf( typeInfo.getProperties(), [name]( const PropertyInfo& prop )
        { return hashed_string::matchesWrittenName( name, getAttributeName( prop ) ); } );
    }

    string XMLFields::getFieldAttributeName( const void* pInstance, const TypeInfo& typeInfo, const void* pField )
    {
        for ( const PropertyInfo& prop : typeInfo.getProperties() )
        {
            if ( prop.getRawPointer( pInstance ) == pField )
                return XMLFields::getAttributeName( prop );
        }
        SW_ASSERT( false && "XMLFields::getFieldAttributeName: the field is not a PROPERTY of the type" );
        return string();
    }

    const utf8* XMLFields::findFieldText( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField )
    {
        return node.findAttribute( getFieldAttributeName( pInstance, typeInfo, pField ).c_str() );
    }

    void XMLFields::writeFieldText( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField, string_view text )
    {
        node.setAttribute( getFieldAttributeName( pInstance, typeInfo, pField ).c_str(), text );
    }

    XMLNode XMLFields::findFieldChild( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField )
    {
        return node.findChild( getFieldAttributeName( pInstance, typeInfo, pField ).c_str() );
    }

    XMLNode XMLFields::appendFieldChild( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField )
    {
        return node.appendChild( getFieldAttributeName( pInstance, typeInfo, pField ).c_str() );
    }

    bool XMLFields::readProperties( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, ValidationContext& context,
                                    AcceptAttributeFunction pfnOtherSchema, AcceptAttributeFunction pfnOtherChild )
    {
        SW_ASSERT( pDefaults != nullptr && "XMLFields::readProperties: the defaults instance is missing - use overlayProperties to keep unwritten fields" );
        return readAttributes( node, pInstance, pDefaults, typeInfo, context, pfnOtherSchema, nullptr, pfnOtherChild );
    }

    bool XMLFields::overlayProperties( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, ValidationContext& context, AcceptAttributeFunction pfnOtherSchema,
                                       AcceptAttributeFunction pfnOtherChild )
    {
        return readAttributes( node, pInstance, nullptr, typeInfo, context, pfnOtherSchema, nullptr, pfnOtherChild );
    }

    bool XMLFields::readAttributes( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, ValidationContext& context,
                                    AcceptAttributeFunction pfnOtherSchema, PropertyWrittenSet* pOutWritten, AcceptAttributeFunction pfnOtherChild )
    {
        using Internal = XMLFieldsInternal;
        // 오류 줄에 원소 이름과 id 를 함께 적는다(같은 원소가 여럿이면 어느 것인지 알아야 고친다). id 가 없는 줄(`<item name="…">`)은 이름을 적는다.
        const utf8* const                        pID   = node.findAttribute( "id" );
        const utf8* const                        pName = pID == nullptr ? node.findAttribute( "name" ) : nullptr;
        StringBuilder<constant::buffer::kMax256> element;
        element.append( node.getName() != nullptr ? node.getName() : "?" );
        if ( pID != nullptr )
            element.appendFormat( " id=\"%#\"", pID );
        else if ( pName != nullptr )
            element.appendFormat( " name=\"%#\"", pName );
        const utf8* const       pElement         = element.c_str();
        const SerializeContext& serializeContext = SerializeContext::getDefault( SerializePurpose::Authoring );
        const PropertyListView  listProperty     = typeInfo.getProperties();
        bool                    bOk              = true;
        // 칸마다의 속성 이름은 한 번만 만든다 — 속성마다 칸 수만큼 글을 새로 만들지 않는다.
        vector<string> listAttributeName;
        vector<uint8>  listWritten( listProperty.size(), uint8{ 0 } );      // 범위는 적힌 칸만 본다 — 적지 않은 칸은 코드의 초기값이다
        vector<uint8>  listElementField( listProperty.size(), uint8{ 0 } ); // 자식 원소로 적는 칸(`isElementField`)
        listAttributeName.reserve( listProperty.size() );
        optional<size_t> extraProperty; // 선언하지 않은 이름을 받는 목록 칸(`ExtraAttributeList`)
        optional<size_t> textProperty;  // 원소의 본문 글을 받는 칸(`PROPERTY( XMLForm = Text )`)
        size_t           extraCount = 0;
        for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
        {
            const PropertyInfo& prop = listProperty[propIndex];
            listAttributeName.push_back( XMLFields::getAttributeName( prop ) );
            listElementField[propIndex] = Internal::isElementField( prop, serializeContext ) ? uint8{ 1 } : uint8{ 0 };
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::ExtraAttributes ) )
                extraProperty = propIndex;
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::ElementText ) )
                textProperty = propIndex;
        }
        const string_view bodyText = textProperty.has_value() && node.isValid() ? StringUtil::trim( node.getText() ) : string_view{};

        // 1) 적힌 속성마다 칸을 찾아 읽는다. 모르는 이름은 오타다 — 조용히 넘기면 그 칸은 기본값으로 남는다.
        for ( XMLNode::Attribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            const utf8* const   pAttributeName = attribute.getName() != nullptr ? attribute.getName() : "";
            const string_view   attributeName{ pAttributeName };
            const PropertyInfo* pFound    = nullptr;
            bool                bRepeated = false;
            for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
            {
                // 열린 이름 목록은 제 칸 이름으로는 읽지 않는다 — 그 이름도 데이터가 정한 이름 하나다. 자식 원소 칸 · 본문 칸을 속성으로 적은 것은 모르는 이름이다.
                const bool bNoAttribute = extraProperty == propIndex || textProperty == propIndex || listElementField[propIndex] != 0;
                if ( bNoAttribute || hashed_string::matchesWrittenName( attributeName, listAttributeName[propIndex] ) == false )
                    continue;
                pFound                 = &listProperty[propIndex];
                bRepeated              = listWritten[propIndex] != 0;
                listWritten[propIndex] = uint8{ 1 };
            }
            // 글을 읽은 문서는 같은 이름의 속성 둘을 파서가 먼저 거절한다(`Xml.ParseError`). 구운 문서 · 코드로 지은 원소에서도 뒤의 값이 앞의 값을 말없이 덮지 않게 한다.
            if ( bRepeated )
            {
                context.addError( "XMLFields.RepeatedField", "<%# %#=...> is written more than once", pElement, attributeName );
                bOk = false;
                continue;
            }
            // 형식의 칸이 먼저다. 다른 읽기가 맡는 이름(@p pfnOtherSchema) · 공용 머리는 칸이 아닌 이름에만 쓴다(술어가 칸 이름을 덮으면 그 칸이 조용히 기본값으로 남는다).
            const bool        bOtherReader = pfnOtherSchema != nullptr && pfnOtherSchema( pAttributeName );
            const utf8* const pValue       = attribute.getValue() != nullptr ? attribute.getValue() : "";
            const bool        bExtra       = pFound == nullptr && bOtherReader == false && extraProperty.has_value();
            if ( bExtra )
            {
                const PropertyInfo& extra = listProperty[*extraProperty];
                if ( appendExtraAttribute( extra, pInstance, extraCount, attributeName, pValue ) )
                {
                    ++extraCount;
                    listWritten[*extraProperty] = uint8{ 1 };
                    continue;
                }
                context.addError( "XMLFields.ValueUnreadable", "<%# %#=\"%#\"> cannot be read as an entry of %#", pElement, attributeName, pValue, extra._typeName.c_str() );
                bOk = false;
                continue;
            }
            const bool bNotAField = bOtherReader || isCommonHeaderName( attributeName );
            if ( pFound == nullptr && bNotAField )
                continue;
            if ( pFound == nullptr )
            {
                context.addError( "XMLFields.UnknownField", "<%# %#=...> is not a field of %#%#", pElement, attributeName, typeInfo._name.c_str(),
                                  ClosestName::makeHintFrom( attributeName, listAttributeName ) );
                bOk = false;
                continue;
            }
            if ( Internal::readAttributeText( *pFound, pInstance, pValue, serializeContext ) == false )
            {
                context.addError( "XMLFields.ValueUnreadable", "<%# %#=\"%#\"> cannot be read as %#", pElement, attributeName, pValue, pFound->_typeName.c_str() );
                bOk = false;
            }
        }

        // 1-1) 자식 원소 칸을 읽는다. 칸이 없는 형식도 자식을 본다 — 부르는 쪽이 이어 읽는다고 밝힌 이름(@p pfnOtherChild)이 아니면 아무도 읽지 않는 오타다.
        bOk = Internal::hasOnlyKnownChildren( node, typeInfo, serializeContext, context, pfnOtherChild ) && bOk;
        for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
        {
            if ( listElementField[propIndex] == 0 )
                continue;
            bool bWritten          = false;
            bOk                    = Internal::readElementField( node, listProperty[propIndex], listAttributeName[propIndex], pInstance, pDefaults, serializeContext, context, bWritten ) && bOk;
            listWritten[propIndex] = bWritten ? uint8{ 1 } : uint8{ 0 };
        }

        // 1-2) 본문 칸(`PROPERTY( XMLForm = Text )`)은 원소의 글을 읽는다. 빈 본문은 적지 않은 것이다.
        if ( bodyText.empty() == false )
        {
            listWritten[*textProperty] = uint8{ 1 };
            if ( Internal::readAttributeText( listProperty[*textProperty], pInstance, bodyText, serializeContext ) == false )
            {
                context.addError( "XMLFields.ValueUnreadable", "<%#> text cannot be read as %#", pElement, listProperty[*textProperty]._typeName.c_str() );
                bOk = false;
            }
        }

        // 2) 적지 않은 칸은 형식의 기본값으로 되돌린다. 값이 이미 같으면(새 인스턴스) 베끼지 않는다.
        //    표시 없는 컨테이너는 두 직렬화기의 `applyPropertyDefault` 처럼 건드리지 않는다.
        if ( pDefaults != nullptr )
        {
            for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
            {
                const PropertyInfo& prop          = listProperty[propIndex];
                const string&       attributeName = listAttributeName[propIndex];
                const bool          bOptional     = PropertySerializer::findOptional( prop ) != nullptr;
                const bool          bList         = prop._bIsContainer == SW_TRUE && bOptional == false && listElementField[propIndex] == 0;
                if ( listWritten[propIndex] != 0 || bList )
                    continue;
                if ( PropertySerializer::restorePropertyValue( prop, ObjectAddress{ pDefaults }, MutableObjectAddress{ pInstance }, serializeContext ) == false )
                {
                    context.addError( "XMLFields.DefaultUnrestored", "<%#> %# could not return to its default (%#)", pElement, attributeName.c_str(), typeInfo._name.c_str() );
                    bOk = false;
                }
            }
        }

        // 3) 필수 칸이 빠졌는지 본다. 초기값은 형식일 뿐이라 대신 쓰지 않는다. 판정은 JSON 키 읽기와 한 함수다.
        PropertyConstraints::forEachMissingRequired( listProperty, [&]( const size_t propIndex, string& outText, bool& outbText )
        {
            if ( listElementField[propIndex] != 0 )
                return listWritten[propIndex] != 0;
            if ( textProperty == propIndex )
            {
                outText  = string( bodyText );
                outbText = true;
                return bodyText.empty() == false;
            }
            const utf8* const pAttribute = node.findAttribute( listAttributeName[propIndex].c_str() );
            if ( pAttribute == nullptr )
                return false;
            outText  = pAttribute;
            outbText = true;
            return true;
        }, [&]( const size_t propIndex )
        {
            const utf8* pFormat = listElementField[propIndex] != 0 ? "<%#> needs <%#> (%#)" : "<%#> needs %#=\"...\" (%#)";
            if ( textProperty == propIndex )
                pFormat = "<%#> needs its text for %# (%#)";
            context.addError( "XMLFields.RequiredFieldMissing", pFormat, pElement, listAttributeName[propIndex].c_str(), typeInfo._name.c_str() );
            bOk = false;
        } );

        // 3-1) 적은 목록이 비면 적다 만 것이다(`PROPERTY( NonEmpty )`).
        for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
        {
            if ( listWritten[propIndex] == 0 || PropertyConstraints::isDeclaredNonEmptyButEmpty( listProperty[propIndex], ObjectAddress{ pInstance } ) == false )
                continue;
            context.addError( "XMLFields.EmptyList", "<%#> has an empty %# (%#)", pElement, listAttributeName[propIndex].c_str(), typeInfo._name.c_str() );
            bOk = false;
        }

        // 4) 범위는 자르지 않고 알린다 — 잘라 쓰면 데이터의 실수가 다른 값으로 조용히 돈다. 범위의 원본은 `PROPERTY( Min · Max )` 하나다.
        //    적힌 칸만 본다: 적지 않은 칸은 코드의 초기값이라 파일의 실수가 아니다(필수 칸이 빠지면 그 초기값의 범위 오류가 덧붙어 원인을 가렸다).
        vector<string> listRangeError;
        for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
        {
            // 자식 원소 칸의 구조체는 그 원소를 읽을 때 이미 보았다. 그 목록의 길이(`MaxCount`)만 여기서 본다.
            const PropertyInfo& prop       = listProperty[propIndex];
            const bool          bReadByRow = listElementField[propIndex] != 0 && Internal::isRangeCheckedByRows( prop, serializeContext );
            if ( listWritten[propIndex] != 0 && bReadByRow == false )
                PropertyConstraints::collectPropertyRangeErrors( prop, ObjectAddress{ pInstance }, string(), listRangeError );
        }
        bOk = Internal::reportRangeErrors( listRangeError, typeInfo, pElement, context ) && bOk;

        // 5) 읽기 검사(`REFLECT( ReadValidate )`)는 세 직렬화기의 읽기 끝처럼 여기서도 돈다. 행동 트리 동작 칸(`task="flag.set" flag="…"`)의 이름 대조가 이 길이다.
        bOk = Internal::reportReadCheck( typeInfo, pInstance, pElement, serializeContext, context ) && bOk;
        // 6) 읽은 뒤 처리(`SW_SERIALIZE_POST_READ`)도 세 직렬화기의 읽기 끝처럼 여기서 돈다 — 카탈로그가 바로 읽는 정의와 다른 정의의 칸으로 든 것이 같은 값을 얻는다.
        if ( bOk )
            SerializePostReadEntry::apply( typeInfo._fullyQualifiedName.view(), pInstance );
        if ( pOutWritten != nullptr )
            pOutWritten->_listWritten = std::move( listWritten );
        return bOk;
    }

    bool XMLFields::readPropertiesAndReport( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName,
                                             AcceptAttributeFunction pfnOtherSchema, AcceptAttributeFunction pfnOtherChild )
    {
        ValidationContext context( sourceName );
        const bool        bRead = readProperties( node, pInstance, pDefaults, typeInfo, context, pfnOtherSchema, pfnOtherChild );
        (void)context.report();
        return bRead;
    }

    bool XMLFields::readSourceProperties( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, const XMLSourceText& source, ValidationContext& context,
                                          AcceptAttributeFunction pfnOtherChild )
    {
        ValidationContext issues;
        const bool        bRead = readAttributes( node, pInstance, nullptr, typeInfo, issues, nullptr, nullptr, pfnOtherChild );
        source.addIssues( context, node, issues );
        return bRead;
    }

    void XMLFields::writeProperties( const XMLNode& node, const void* pInstance, const void* pDefaults, const TypeInfo& typeInfo )
    {
        writeProperties( node, pInstance, pDefaults, typeInfo, true );
    }

    void XMLFields::writeProperties( const XMLNode& node, const void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, bool bElements )
    {
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        for ( const PropertyInfo& prop : typeInfo.getProperties() )
        {
            if ( XMLFieldsInternal::isElementField( prop, context ) )
            {
                if ( bElements )
                    XMLFieldsInternal::writeElementField( node, prop, pInstance, pDefaults, context );
                continue;
            }
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::ElementText ) )
            {
                XMLFieldsInternal::writeElementText( node, prop, pInstance, pDefaults, context );
                continue;
            }
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::ExtraAttributes ) )
            {
                XMLFieldsInternal::writeExtraAttributes( node, prop, pInstance, context );
                continue;
            }
            // optional 칸은 원소 하나를 속성으로 쓰고, 비었으면 쓰지 않는다(읽기는 없는 속성을 빈 값으로 둔다).
            const bool bOptional = PropertySerializer::findOptional( prop ) != nullptr;
            if ( const ISequenceContainerWrapper* const pList = PropertySerializer::findTextList( prop, context ) )
            {
                const bool bDefaultList = pDefaults != nullptr && prop._metadata->hasFlag( PropertyMetadataFlag::Required ) == false &&
                                          PropertySerializer::isPropertyValueEqual( prop, ObjectAddress{ pInstance }, ObjectAddress{ pDefaults }, context );
                if ( bDefaultList == false )
                    node.setAttribute( XMLFields::getAttributeName( prop ).c_str(), string_view{ XMLFieldsInternal::formatTextList( prop, *pList, pInstance, context ) } );
                continue;
            }
            const bool bNotAttribute = prop._bIsContainer == SW_TRUE && bOptional == false; // 맵 · 중첩 컨테이너
            if ( bNotAttribute || ValueSerializer::canCarryValueType( bOptional ? prop._container._elementTypeName : prop._typeName, context ) == false )
                continue;
            if ( PropertySerializer::isOptionalEmpty( prop, ObjectAddress{ pInstance } ) )
                continue;
            const string text         = PropertySerializer::formatPropertyText( prop, ObjectAddress{ pInstance }, context );
            const bool   bOmitDefault = pDefaults != nullptr && prop._metadata->hasFlag( PropertyMetadataFlag::Required ) == false && PropertySerializer::isOptionalEmpty( prop, ObjectAddress{ pDefaults } ) == false;
            if ( bOmitDefault && text == PropertySerializer::formatPropertyText( prop, ObjectAddress{ pDefaults }, context ) )
                continue;
            node.setAttribute( XMLFields::getAttributeName( prop ).c_str(), string_view{ text } );
        }
    }
} // namespace sw
