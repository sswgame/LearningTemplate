#include "pch.h"

#include "Dev/Engine/Client/UI/Document/Serialization/UIDocumentWriter.h"

#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/UI/Animation/UIAnimation.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Widget/UserWidget.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct UIDocumentWriterInternal
        {
            /**
             * @brief 지금 값 요소 @p current 중 기본값 요소 @p defaults 와 다른 것만 @p destination 에 옮겨 적습니다. 무엇이든 적었으면 true 입니다.
             * @details 속성은 하나씩, 구조체 필드 요소는 재귀로 필드마다, 컨테이너 필드 요소는 다르면 통째로 적는다(요소 순서가 의미를 가지기 때문이다).
             */
            [[nodiscard]] static bool writeDifference( const XMLNode& current, const XMLNode& defaults, const XMLNode& destination, const TypeInfo& type )
            {
                bool bWritten{ false };
                for ( XMLNode::Attribute attribute = current.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                {
                    const utf8* pDefault = defaults.isValid() ? defaults.findAttribute( attribute.getName() ) : nullptr;
                    if ( pDefault != nullptr && StringUtil::equals( pDefault, attribute.getValue() ) )
                        continue;
                    destination.setAttribute( attribute.getName(), attribute.getValue() );
                    bWritten = true;
                }
                for ( const XMLNode child : current.children() )
                {
                    const XMLNode       defaultChild = defaults.isValid() ? defaults.findChild( child.getName() ) : XMLNode{};
                    const PropertyInfo* pProperty    = type.findPropertyByNameText( child.getName() );
                    const bool          bStruct      = pProperty != nullptr && pProperty->_bIsContainer == SW_FALSE;
                    const TypeInfo*     pNestedType  = bStruct ? engine::EngineScopeUtil::getSubsystem<TypeRegistry>().findType( pProperty->_typeName ) : nullptr;
                    if ( pNestedType == nullptr )
                    {
                        if ( defaultChild.isValid() && child.toString() == defaultChild.toString() )
                            continue;
                        (void)destination.appendClone( child );
                        bWritten = true;
                        continue;
                    }
                    // 구조체 필드: 다른 필드가 있을 때만 요소를 남긴다.
                    XMLDocument   scratch;
                    const XMLNode scratchElement = scratch.appendRoot( child.getName() );
                    if ( writeDifference( child, defaultChild, scratchElement, *pNestedType ) )
                    {
                        (void)destination.appendClone( scratchElement );
                        bWritten = true;
                    }
                }
                return bWritten;
            }

            /** @brief 원소 @p element 아래 경로 @p path(`_slot._offsetMin`)의 속성에 @p value 를 적습니다. 가는 길의 원소가 없으면 만듭니다. */
            static void writeAtPath( const XMLNode& element, string_view path, const string& value )
            {
                XMLNode     target = element;
                string_view rest   = path;
                for ( size_t dot = rest.find( '.' ); dot != string_view::npos; dot = rest.find( '.' ) )
                {
                    const string segment( rest.substr( 0, dot ) );
                    XMLNode      child = target.findChild( segment.c_str() );
                    if ( child.isValid() == false )
                        child = target.appendChild( segment.c_str() );
                    target = child;
                    rest.remove_prefix( dot + 1 );
                }
                target.setAttribute( string( rest ).c_str(), value.c_str() );
            }

            /** @brief @p source 를 @p destinationParent 아래로 옮겨 적되, 속성, 자식, 텍스트가 없는 요소(빈 컨테이너 `<_listEvent />`)는 뺍니다. 손으로 쓴 문서와 같은 형태로 만들기 위해서입니다. */
            static void copyWithoutEmptyElements( const XMLNode& source, const XMLNode& destinationParent )
            {
                const XMLNode destination = destinationParent.appendChild( source.getName() );
                for ( XMLNode::Attribute attribute = source.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                {
                    destination.setAttribute( attribute.getName(), attribute.getValue() );
                }
                const utf8* pText = source.getText(); // 글만 든 요소를 비었다고 보지 않으면서 글을 버리면 다시 읽을 때 값이 사라진다
                if ( StringUtil::isNullOrEmpty( pText ) == false )
                    destination.setValue( pText );
                for ( const XMLNode child : source.children() )
                {
                    const bool bEmpty = child.getFirstAttribute().isValid() == false && child.findChild().isValid() == false && StringUtil::isNullOrEmpty( child.getText() );
                    if ( bEmpty == false )
                        copyWithoutEmptyElements( child, destination );
                }
            }

            /** @brief 위젯 @p widget 과 그 자식을 @p parent 아래 원소로 씁니다. */
            static void writeWidget( const Widget& widget, const XMLNode& parent, const vector<UIBindingDef>& listBinding, AssetFieldWrite fieldWrite )
            {
                const TypeInfo* pType = widget.getTypeInfo();
                if ( pType == nullptr )
                    return;
                const XMLNode element = parent.appendChild( pType->_name.c_str() );

                XMLDocument currentDocument;
                XMLDocument defaultDocument;
                if ( currentDocument.parse( XMLSerializer::serialize( &widget, *pType ) ) )
                {
                    const unique_ptr<Widget> defaults  = UIDocumentAsset::createWidget( *pType );
                    const bool               bDefaults = fieldWrite == AssetFieldWrite::OmitDefaults && defaults != nullptr && defaultDocument.parse( XMLSerializer::serialize( defaults.get(), *pType ) );
                    // 다른 필드가 없어도 위젯 요소는 남긴다(타입이 곧 내용이다). 적었는지는 반환하지 않는다
                    (void)writeDifference( currentDocument.getRoot(), bDefaults ? defaultDocument.getRoot() : XMLNode{}, element, *pType );
                }
                for ( const UIBindingDef& binding : listBinding )
                {
                    if ( binding._widget == widget.getID() )
                        writeAtPath( element, binding._propertyPath, binding._expression );
                }

                // 조각의 내용은 조각 문서의 것이므로 요소만 쓴다.
                if ( TypeCastUtil::castTo<const UserWidget>( &widget ) != nullptr )
                    return;
                for ( const unique_ptr<Widget>& child : widget.getChildren() )
                {
                    writeWidget( *child, element, listBinding, fieldWrite );
                }
            }
        };
    } // namespace

    string UIDocumentWriter::write( const UIScreenDef& desc, const vector<string>& listStyleSheet, const Widget& root, const vector<UIBindingDef>& listBinding,
                                    const vector<UIAnimation>& listAnimation, AssetFieldWrite fieldWrite )
    {
        using Internal = UIDocumentWriterInternal;
        XMLDocument   document;
        const XMLNode documentRoot = document.appendRoot( UIDocumentAsset::kRootElementName );
        documentRoot.setAttribute( kSchemaVersionKey, UIDocumentAsset::kVersion );

        // 화면 서술은 기본값과 다른 필드가 있을 때만 쓴다.
        XMLDocument       currentDesc;
        XMLDocument       defaultDesc;
        const UIScreenDef defaults{};
        const TypeInfo&   descType = *UIScreenDef::StaticType();
        if ( currentDesc.parse( XMLSerializer::serialize( &desc, descType ) ) && defaultDesc.parse( XMLSerializer::serialize( &defaults, descType ) ) )
        {
            XMLDocument   scratch;
            const XMLNode scratchElement = scratch.appendRoot( descType._name.c_str() );
            if ( Internal::writeDifference( currentDesc.getRoot(), fieldWrite == AssetFieldWrite::OmitDefaults ? defaultDesc.getRoot() : XMLNode{}, scratchElement, descType ) )
                (void)documentRoot.appendClone( scratchElement );
        }

        if ( listStyleSheet.empty() == false )
        {
            const XMLNode list = documentRoot.appendChild( SW_PROPERTY_NAME_TEXT( UIDocumentAsset, _listStyleSheet ) );
            for ( const string& path : listStyleSheet )
            {
                list.appendChild( kXMLItemTag ).setValue( string_view{ AssetIndex::makeIndexedReferenceText( path ) } );
            }
        }

        // 애니메이션은 컨테이너(UIAnimationList)로 직렬화한 `_listAnimation` 요소를 그대로 옮긴다.
        if ( listAnimation.empty() == false )
        {
            UIAnimationList holder{};
            holder._listAnimation = listAnimation;
            XMLDocument animationDocument;
            if ( animationDocument.parse( XMLSerializer::serialize( &holder, *UIAnimationList::StaticType() ) ) )
            {
                const XMLNode list = animationDocument.getRoot().findChild( SW_PROPERTY_NAME_TEXT( UIAnimationList, _listAnimation ) );
                if ( list.isValid() )
                    Internal::copyWithoutEmptyElements( list, documentRoot );
            }
        }

        Internal::writeWidget( root, documentRoot, listBinding, fieldWrite );
        return document.saveToString();
    }
} // namespace sw
