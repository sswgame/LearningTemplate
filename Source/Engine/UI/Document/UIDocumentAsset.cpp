#include "pch.h"

#include "Engine/UI/Document/UIDocumentAsset.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Task/TaskArgs.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Serialization/Compose/AssetComposer.h"
#include "Engine/Serialization/Compose/AssetTags.h"
#include "Engine/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLElementRow.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/Widgets/UserWidget.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct UIDocumentAssetInternal
        {
            static constexpr utf8       kScreenDescElement[]     = "UIScreenDef";
            static constexpr utf8       kStyleSheetListElement[] = "_listStyleSheet";
            static constexpr utf8       kAnimationListElement[]  = "_listAnimation";
            static constexpr utf8       kItemElement[]           = "item";
            static constexpr utf8       kFragmentProperty[]      = "_document";
            static constexpr ReadLimits kFragmentLimits          = ReadLimits::depthOnly( 16 ); ///< 조각 안의 조각 깊이 상한입니다(자기를 다시 부르는 연쇄는 그 전에 잡으므로 이것은 안전망입니다).
            /**
             * 문서 한 장의 상한입니다. 개수는 위젯 수(노드마다 속성 XML 사본을 만든다), 바이트는 펼친 글(가장 큰 엔진 문서는 8 KB), 깊이는 요소 중첩(루트 위젯이 1)이다.
             * 파서 · 스타일 · 레이아웃 · 그리기가 중첩 깊이만큼 재귀하므로 모드 · 외부 팩 문서는 스택을 다 쓰기 전에 읽기 오류로 멈춘다.
             * 조각을 이은 트리 전체의 깊이는 만들 때(`InstantiateContext`) 같은 수로 다시 본다.
             */
            static constexpr ReadLimits kDocumentLimits{ 16384, uint64{ 4 } << 20, Widget::kTreeLimits._maxDepth };

            /** @brief 파싱 한 번의 컨텍스트입니다. 원문(줄 번호)과 경로, 결과를 가집니다. */
            struct ParseContext
            {
                XMLSourceText    _source; ///< 조건 · 층을 펼친 글을 읽었으면 원문이 비어 줄 번호를 적지 않는다
                UIDocumentAsset* _pAsset;

                uint32 findLine( const XMLNode& node ) const { return _source.findLine( node ); }

                /** @brief 읽기 오류 `경로:줄: 까닭` 을 @p context 에 적고 false 입니다. 오류는 모두 모아 `parse` 끝에서 한 번 돌려준다. */
                bool fail( ValidationContext& context, const XMLNode& node, string_view message ) const
                {
                    _source.addError( context, "UIDocument.Invalid", node, message );
                    return false;
                }

                /** @brief 요소 @p element 가 깊이 @p depth 로 상한을 넘으면 오류를 적고 true 입니다. */
                bool failIfTooDeep( const XMLNode& element, const uint32 depth, ValidationContext& context ) const
                {
                    if ( kDocumentLimits.allowsDepth( depth ) )
                        return false;
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "'%#' is nested deeper than %# elements", element.getName(), kDocumentLimits._maxDepth );
                    fail( context, element, message );
                    return true;
                }

                /** @brief 구조체나 컨테이너 필드 요소 @p source 를 @p destinationParent 아래로 옮겨 적고, 그 안의 바인딩 속성은 분리해 @p inoutNode 에 모읍니다. */
                [[nodiscard]] bool copyPropertyElement( const XMLNode& source, const XMLNode& destinationParent, const string& path,
                                                        UIDocumentNode& inoutNode, const uint32 depth, ValidationContext& context ) const
                {
                    if ( failIfTooDeep( source, depth, context ) )
                        return false;
                    const XMLNode destination = destinationParent.appendChild( source.getName() );
                    for ( XMLAttribute attribute = source.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                    {
                        if ( isBindingValue( attribute.getValue() ) )
                        {
                            StringBuilder<constant::buffer::kMax256> propertyPath;
                            propertyPath.appendFormat( "%#.%#", path, attribute.getName() );
                            inoutNode._listBinding.push_back( UIBindingDef{ string( propertyPath.view() ), string( attribute.getValue() ), kInvalidWidgetID, findLine( source ) } );
                            continue;
                        }
                        destination.appendAttribute( attribute.getName(), attribute.getValue() );
                    }
                    const utf8* pText = source.getText();
                    if ( StringUtil::isNullOrEmpty( pText ) == false )
                        destination.setValue( pText );
                    for ( XMLNode child = source.findChild(); child.isValid(); child = child.findNextSibling() )
                    {
                        StringBuilder<constant::buffer::kMax256> childPath;
                        childPath.appendFormat( "%#.%#", path, child.getName() );
                        if ( copyPropertyElement( child, destination, string( childPath.view() ), inoutNode, depth + 1, context ) == false )
                            return false;
                    }
                    return true;
                }

                /** @brief 위젯 요소 @p element(깊이 @p depth)를 노드로 파싱해 문서 끝에 붙이고(자식은 그 뒤에), 그 인덱스를 @p outIndex 에 적습니다. */
                [[nodiscard]] bool parseWidget( const XMLNode& element, const uint32 depth, uint32& outIndex, ValidationContext& context ) const
                {
                    if ( failIfTooDeep( element, depth, context ) )
                        return false;
                    if ( kDocumentLimits.allowsCounted( _pAsset->_listNode.size() + 1 ) == false )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormat( "document has more than %# widgets", kDocumentLimits._maxCount );
                        return fail( context, element, message );
                    }
                    const utf8*     pTag  = element.getName();
                    const TypeInfo* pType = findWidgetType( pTag );
                    if ( pType == nullptr )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "'%#' is not a widget type", pTag );
                        return fail( context, element, message );
                    }

                    UIDocumentNode node{};
                    node._typeName   = pType->_name;
                    node._sourceLine = findLine( element );

                    // 위젯 PROPERTY 로 읽을 요소만 남긴 사본이다. 자식 위젯과 바인딩 식은 분리한다.
                    XMLDocument   propertyDocument;
                    const XMLNode propertyRoot = propertyDocument.appendRoot( pType->_name.c_str() );
                    for ( XMLAttribute attribute = element.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                    {
                        const utf8* pName = attribute.getName();
                        if ( isKnownProperty( *pType, pName ) == false )
                        {
                            fixed_string<constant::buffer::kMax256> message;
                            message.assignFormatTruncated( "'%#' has unknown attribute '%#'", pTag, pName );
                            return fail( context, element, message );
                        }
                        if ( isBindingValue( attribute.getValue() ) )
                        {
                            node._listBinding.push_back( UIBindingDef{ string( pName ), string( attribute.getValue() ), kInvalidWidgetID, node._sourceLine } );
                            continue;
                        }
                        propertyRoot.appendAttribute( pName, attribute.getValue() );
                    }

                    vector<XMLNode> listChildWidget;
                    for ( XMLNode child = element.findChild(); child.isValid(); child = child.findNextSibling() )
                    {
                        const utf8* pChildName = child.getName();
                        if ( findWidgetType( pChildName ) != nullptr )
                        {
                            listChildWidget.push_back( child );
                            continue;
                        }
                        if ( isKnownProperty( *pType, pChildName ) == false )
                        {
                            fixed_string<constant::buffer::kMax256> message;
                            message.assignFormatTruncated( "'%#' has unknown element <%#>", pTag, pChildName );
                            return fail( context, child, message );
                        }
                        if ( copyPropertyElement( child, propertyRoot, string( pChildName ), node, depth + 1, context ) == false )
                            return false;
                    }

                    if ( pType->isDerivedFrom( UserWidget::StaticType() ) )
                    {
                        if ( listChildWidget.empty() == false )
                        {
                            fixed_string<constant::buffer::kMax256> message;
                            message.assignFormatTruncated( "'%#' cannot have child widgets - its content is the _document", pTag );
                            return fail( context, listChildWidget.front(), message );
                        }
                        const utf8* pFragment = element.findAttribute( kFragmentProperty );
                        if ( StringUtil::isNullOrEmpty( pFragment ) || isBindingValue( pFragment ) )
                        {
                            fixed_string<constant::buffer::kMax256> message;
                            message.assignFormatTruncated( "'%#' needs a _document path", pTag );
                            return fail( context, element, message );
                        }
                        const expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( pFragment ); // 저장 꼴은 GUID 참조다
                        if ( target.has_value() == false )
                        {
                            fixed_string<constant::buffer::kMax256> message;
                            message.assignFormatTruncated( "_document '%#': %#", pFragment, target.error().message() );
                            return fail( context, element, message );
                        }
                        node._fragment               = normalizeDocumentPath( target->_path );
                        vector<string>& listFragment = _pAsset->_listFragment;
                        VectorUtil::addUnique( listFragment, node._fragment );
                    }
                    else if ( listChildWidget.empty() == false && pType->isDerivedFrom( PanelWidget::StaticType() ) == false )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "'%#' cannot have children - it is not a panel", pTag );
                        return fail( context, listChildWidget.front(), message );
                    }

                    node._propertyXML = propertyDocument.saveToString();
                    outIndex          = static_cast<uint32>( _pAsset->_listNode.size() );
                    _pAsset->_listNode.push_back( std::move( node ) );
                    for ( const XMLNode& child : listChildWidget )
                    {
                        uint32 childIndex{ 0 };
                        if ( parseWidget( child, depth + 1, childIndex, context ) == false )
                            return false;
                        _pAsset->_listNode[outIndex]._listChildIndex.push_back( childIndex );
                    }
                    return true;
                }

                /** @brief 화면 서술 요소를 읽습니다. 모르는 속성이나 읽지 못한 값은 오류입니다. */
                [[nodiscard]] bool parseScreenDesc( const XMLNode& element, ValidationContext& context ) const
                {
                    vector<SchemaOrphanValue> listOrphan;
                    const SerializeReadResult result = XMLSerializer::deserialize( &_pAsset->_screenDesc, *UIScreenDef::StaticType(), element.toString(), SerializeReadParams::soft( listOrphan ) )._result;
                    return acceptSoftRead( element, "UIScreenDef", result, listOrphan, context );
                }

                /** @brief 루트 위젯 하나를 읽습니다. 문서의 첫 노드(0 번)가 된다. */
                [[nodiscard]] bool parseRootWidget( const XMLNode& element, ValidationContext& context ) const
                {
                    uint32 rootIndex{ 0 };
                    return parseWidget( element, 1, rootIndex, context );
                }

                /** @brief 스타일 시트 목록(`<item>경로</item>`)을 읽습니다. */
                [[nodiscard]] bool parseStyleSheetList( const XMLNode& element, ValidationContext& context ) const
                {
                    using Element                          = XMLElementRow<const ParseContext>;
                    static constexpr Element kArrElement[] = {
                        Element::of<&ParseContext::readStyleSheetItem>( kItemElement ),
                    };
                    return XMLElementReadResult::readChildren( *this, element, context, kArrElement, _source ).isClean();
                }

                /** @brief 스타일 시트 목록의 항목 하나를 읽습니다. */
                [[nodiscard]] bool readStyleSheetItem( const XMLNode& item, ValidationContext& context ) const
                {
                    const utf8* pPath = item.getText();
                    if ( StringUtil::isNullOrEmpty( pPath ) )
                        return fail( context, item, "_listStyleSheet has an empty item" );
                    const expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( pPath );
                    if ( target.has_value() == false )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "_listStyleSheet '%#': %#", pPath, target.error().message() );
                        return fail( context, item, message );
                    }
                    _pAsset->_listStyleSheet.push_back( normalizeDocumentPath( target->_path ) );
                    return true;
                }

                /** @brief 애니메이션 목록(`<UIAnimation>` 요소들)을 읽습니다. 모르는 필드, 읽지 못한 값, 이름 없음, 겹친 이름은 오류입니다. */
                [[nodiscard]] bool parseAnimationList( const XMLNode& element, ValidationContext& context ) const
                {
                    UIAnimationList                           list{};
                    vector<SchemaOrphanValue>                 listOrphan;
                    StringBuilder<constant::buffer::kMax4096> text;
                    text.appendFormat( "<UIAnimationList>%#</UIAnimationList>", element.toString() );
                    const SerializeReadResult result = XMLSerializer::deserialize( &list, *UIAnimationList::StaticType(), text.view(), SerializeReadParams::soft( listOrphan ) )._result;
                    if ( acceptSoftRead( element, "_listAnimation", result, listOrphan, context ) == false )
                        return false;
                    vector<UIAnimation>& listAnimation = _pAsset->_listAnimation;
                    for ( UIAnimation& animation : list._listAnimation )
                    {
                        if ( animation._name.empty() )
                            return fail( context, element, "_listAnimation has an animation without _name" );
                        for ( const UIAnimation& other : listAnimation )
                        {
                            if ( other._name == animation._name )
                            {
                                fixed_string<constant::buffer::kMax256> message;
                                message.assignFormatTruncated( "_listAnimation has two animations named '%#'", animation._name.c_str() );
                                return fail( context, element, message );
                            }
                        }
                        listAnimation.push_back( std::move( animation ) );
                    }
                    return true;
                }

                /** @brief 소프트 읽기에 문제가 없는지 봅니다. 있으면 모두 적은 실패입니다(`describeSoftReadProblem`). */
                [[nodiscard]] bool acceptSoftRead( const XMLNode& element, const string_view what, const SerializeReadResult result, const vector<SchemaOrphanValue>& listOrphan,
                                                   ValidationContext& context ) const
                {
                    const string problem = describeSoftReadProblem( what, result, listOrphan );
                    if ( problem.empty() )
                        return true;
                    return fail( context, element, problem );
                }
            };

            /** @brief 생성 한 번의 컨텍스트입니다. 조각 캐시, 지금 지나는 조각 연쇄(자기를 다시 부르는지 판정), 바인딩, 오류를 가집니다. */
            struct InstantiateContext
            {
                UIDocumentCacheSubsystem* _pCache;
                const AssetTagSet*        _pTagOverride; ///< 조각을 찾을 변형의 태그(문서와 같은 것)
                vector<string>            _listFragmentStack;
                vector<UIBindingDef>*     _pOutListBinding;
                string*                   _pError;

                unique_ptr<Widget> failInstantiate( const UIDocumentAsset& document, const UIDocumentNode& node, string_view message ) const
                {
                    *_pError = XMLDocument::makeSourceError( document._path, node._sourceLine, message );
                    return {};
                }

                /**
                 * @brief 노드 @p nodeIndex 와 그 아래를 만듭니다. @p namePrefix 가 있으면(조각 안) 이름을 `접두.이름` 으로 감쌉니다.
                 * @param depth 만들 위젯의 트리 깊이입니다(붙일 패널 아래 첫 위젯이 패널 깊이 + 1). 문서마다 읽을 때 본 깊이를 조각이 이어 붙이므로 여기서 합친 깊이를 본다.
                 */
                unique_ptr<Widget> instantiateNode( const UIDocumentAsset& document, uint32 nodeIndex, const string& namePrefix, uint32 depth )
                {
                    unique_ptr<Widget>    widget;
                    const UIDocumentNode& node = document._listNode[nodeIndex];
                    if ( Widget::kTreeLimits.allowsDepth( depth ) == false )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "widgets nest deeper than %# levels (fragments and the panel it goes under included)", Widget::kTreeLimits._maxDepth );
                        widget = failInstantiate( document, node, message );
                        return widget;
                    }
                    const TypeInfo* pType              = engine::getSubsystem<TypeRegistry>().findType( node._typeName );
                    const bool      bNotWidgetTypeName = pType == nullptr || pType->isAlive() == false || pType->isDerivedFrom( Widget::StaticType() ) == false;
                    if ( bNotWidgetTypeName )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "'%#' is not a widget type", node._typeName.c_str() );
                        widget = failInstantiate( document, node, message );
                        return widget;
                    }

                    widget = UIDocumentAsset::createWidget( *pType );
                    if ( widget == nullptr )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "'%#' cannot be created (abstract or no default constructor)", node._typeName.c_str() );
                        widget = failInstantiate( document, node, message );
                        return widget;
                    }
                    const TypeInfo* pDynamicType = widget->getTypeInfo();
                    if ( pDynamicType == nullptr || pDynamicType->_name != pType->_name )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        message.assignFormatTruncated( "'%#' does not override getTypeInfo()", node._typeName.c_str() );
                        widget = failInstantiate( document, node, message );
                        return widget;
                    }

                    vector<SchemaOrphanValue>               listOrphan;
                    const SerializeReadResult               result = XMLSerializer::deserialize( widget.get(), *pType, node._propertyXML, SerializeReadParams::soft( listOrphan ) )._result;
                    fixed_string<constant::buffer::kMax256> what;
                    what.assignFormatTruncated( "'%#'", node._typeName.c_str() );
                    const string problem = describeSoftReadProblem( what, result, listOrphan );
                    if ( problem.empty() == false )
                    {
                        widget = failInstantiate( document, node, problem );
                        return widget;
                    }

                    widget->synchronizeProperties(); // 세터를 거치지 않았다 — 값의 제한과 보이는 글을 여기서 맞춘다

                    if ( namePrefix.empty() == false && widget->getName().empty() == false )
                    {
                        StringBuilder<constant::buffer::kMax256> name;
                        name.appendFormat( "%#.%#", namePrefix, widget->getName().c_str() );
                        widget->setName( hashed_string( name.c_str() ) );
                    }
                    for ( const UIBindingDef& binding : node._listBinding )
                    {
                        UIBindingDef instanceBinding = binding;
                        instanceBinding._widget      = widget->getID();
                        _pOutListBinding->push_back( std::move( instanceBinding ) );
                    }

                    PanelWidget* pPanel = castTo<PanelWidget>( widget.get() );
                    if ( node._fragment.empty() == false )
                    {
                        if ( pPanel == nullptr )
                        {
                            widget = failInstantiate( document, node, "a fragment needs a panel to hold it" );
                            return widget;
                        }
                        vector<string>& listStack  = _listFragmentStack;
                        const bool      bRecursive = VectorUtil::contains( listStack, node._fragment );
                        const bool      bTooDeep   = listStack.size() >= kFragmentLimits._maxDepth;
                        if ( bRecursive || bTooDeep )
                        {
                            StringBuilder<constant::buffer::kMax256> chain;
                            chain.append( bRecursive ? "fragment includes itself: " : "fragments nest too deep: " );
                            for ( const string& path : listStack )
                            {
                                chain.appendFormat( "%# -> ", path );
                            }
                            chain.append( node._fragment );
                            widget = failInstantiate( document, node, chain.view() );
                            return widget;
                        }
                        const expected<shared_ptr<const UIDocumentAsset>> loaded = _pCache->acquire( node._fragment, *_pTagOverride );
                        if ( loaded.has_value() == false )
                        {
                            fixed_string<constant::buffer::kMax256> message;
                            message.assignFormatTruncated( "fragment '%#' is not loaded: %#: %#", node._fragment, loaded.error().message(), loaded.error().detail() );
                            widget = failInstantiate( document, node, message );
                            return widget;
                        }
                        const shared_ptr<const UIDocumentAsset>& fragment = *loaded;
                        // 조각 안의 이름은 이 위젯의 (감싼) 이름으로 감싼다. 이름 없는 조각은 바깥 접두를 그대로 넘긴다.
                        string childPrefix = namePrefix;
                        if ( widget->getName().empty() == false )
                            childPrefix = widget->getName().c_str();
                        listStack.push_back( node._fragment );
                        unique_ptr<Widget> child = instantiateNode( *fragment, 0, childPrefix, depth + 1 );
                        listStack.pop_back();
                        if ( child == nullptr )
                        {
                            widget.reset();
                            return widget;
                        }
                        pPanel->addChild( std::move( child ) );
                        return widget;
                    }

                    for ( const uint32 childIndex : node._listChildIndex )
                    {
                        unique_ptr<Widget> child = instantiateNode( document, childIndex, namePrefix, depth + 1 );
                        if ( child == nullptr )
                        {
                            widget.reset();
                            return widget;
                        }
                        pPanel->addChild( std::move( child ) );
                    }
                    return widget;
                }
            };

            /** @brief 속성 값이 바인딩 식(`{` 로 시작)인지 판정합니다. 식은 값으로 읽지 않고 분리합니다. */
            static bool isBindingValue( const utf8* pValue ) { return pValue != nullptr && pValue[0] == '{'; }

            /** @brief 요소 이름 @p pName 으로 만들 수 있는 위젯 타입이면 그 타입을 반환합니다. 파일의 이름을 전역 이름 테이블에 넣지 않고 찾기만 합니다. */
            static const TypeInfo* findWidgetType( const utf8* pName )
            {
                if ( StringUtil::isNullOrEmpty( pName ) )
                    return nullptr;
                const hashed_string name = hashed_string::findInterned( string_view( pName ) );
                if ( name.empty() )
                    return nullptr;
                const TypeInfo* pType          = engine::getSubsystem<TypeRegistry>().findType( name );
                const bool      bNotWidgetType = pType == nullptr || pType->isAlive() == false || pType->isDerivedFrom( Widget::StaticType() ) == false;
                if ( bNotWidgetType )
                    return nullptr;
                return pType;
            }
            /** @brief 원소 이름 @p pName 이 위젯 형식이면 true 입니다(루트 표의 받는 함수 줄). */
            static bool isWidgetName( const utf8* pName ) { return findWidgetType( pName ) != nullptr; }

            /** @brief @p pName 이 타입(상속 포함)의 프로퍼티 이름이나 별칭인지 판정합니다(대소문자 무시이며, 직렬화의 이름 맞춤과 같습니다). */
            static bool isKnownProperty( const TypeInfo& type, const utf8* pName )
            {
                return StringUtil::isNullOrEmpty( pName ) == false && type.findPropertyByNameText( pName ) != nullptr;
            }

            /** @brief 경로를 정규화해 적습니다(캐시 키와 조각 연쇄 비교용). */
            static string normalizeDocumentPath( string_view path ) { return PathText::normalizePath( path ).str(); }

            /** @brief orphan 하나를 `이름 = '텍스트'` 로 적습니다(안쪽 요소면 타입 이름이 앞에 붙습니다). */
            static string describeOrphan( const SchemaOrphanValue& orphan )
            {
                string description = orphan.getDisplayName();
                if ( orphan._text.empty() == false )
                {
                    description += "' = '";
                    description += orphan._text;
                }
                return description;
            }

            /**
             * @brief 소프트 읽기 결과에서 문제를 모두 한 줄로 적습니다. 문제가 없으면 빈 글입니다.
             * @details 첫 문제에서 멈추지 않는다 — 범위 밖 값 하나가 같은 요소의 모르는 이름 · 읽지 못한 값을 삼키지 않게(C-60).
             */
            static string describeSoftReadProblem( const string_view what, const SerializeReadResult result, const vector<SchemaOrphanValue>& listOrphan )
            {
                StringBuilder<constant::buffer::kMax512> problem;
                if ( result == SerializeReadResult::NotParsed )
                {
                    problem.appendFormat( "%# cannot be read", what );
                    return string( problem.view() );
                }
                for ( const SchemaOrphanValue& orphan : listOrphan )
                {
                    if ( problem.size() == 0 )
                        problem.appendFormat( "%# has unknown or unreadable '", what );
                    else
                        problem.append( ", '" );
                    problem.appendFormat( "%#'", describeOrphan( orphan ) );
                }
                // 읽지 못한 칸 · 범위 밖 값은 읽기 공통 끝이 칸마다 로그로 알렸다.
                if ( result == SerializeReadResult::Rejected )
                {
                    if ( problem.size() == 0 )
                        problem.appendFormat( "%# has", what );
                    else
                        problem.append( "; and" );
                    problem.append( " a field that cannot be read or is outside its PROPERTY( Min, Max )" );
                }
                return string( problem.view() );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    expected<void> UIDocumentAsset::parse( string_view sourceText, string_view path, const AssetComposeContext& composeContext, UIDocumentAsset& outAsset )
    {
        using Internal = UIDocumentAssetInternal;
        UIDocumentAsset asset{};
        asset._path = Internal::normalizeDocumentPath( path );

        // 에셋 글의 한 길(조건 · 층)을 지난다 — 예전에는 원문을 바로 읽어 `_when="screen.compact"` 가 풀리지 않았다(`docs/agents/Platform.md`).
        string flatText;
        bool   bComposed = false;
        if ( AssetComposer::compose( sourceText, path, composeContext, flatText, bComposed ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the UI document could not be composed (the log says why)", path } );
        const string_view text = bComposed ? string_view( flatText ) : sourceText;
        if ( Internal::kDocumentLimits.allowsByteCount( text.size() ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the UI document is larger than the document byte limit", path } );

        XMLDocument document;
        if ( document.parse( text, path ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the UI document is not well-formed XML", document.getLastError() } );
        Internal::ParseContext context{
            XMLSourceText{ path, bComposed ? string_view{} : sourceText },
            &asset
        };
        const XMLNode root = document.getRoot();
        if ( root.isValid() == false || root.isNamed( UIDocumentAsset::kRootElementName ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the UI document is invalid", XMLDocument::makeSourceError( path, 1, "the root element must be <UIDocument>" ) } );

        // 루트 속성은 버전 번호 하나뿐이다. 이전 형식 리더는 없다.
        ValidationContext issues;
        bool              bVersioned{ false };
        for ( XMLAttribute attribute = root.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            if ( attribute.isNamed( sw::kSchemaVersionKey ) == false )
            {
                fixed_string<constant::buffer::kMax256> message;
                message.assignFormatTruncated( "UIDocument has unknown attribute '%#'", attribute.getName() );
                context.fail( issues, root, message );
                continue;
            }
            int32 version{ 0 };
            if ( StringUtil::parseInt( string( attribute.getValue() ), version ) == false || version != static_cast<int32>( UIDocumentAsset::kVersion ) )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%#%#' is not supported (expected %#)", string( "_schemaVersion '" ), attribute.getValue(), UIDocumentAsset::kVersion );
                context.fail( issues, root, textBuilder.view() );
            }
            bVersioned = true;
        }
        if ( bVersioned == false )
            context.fail( issues, root, "UIDocument needs _schemaVersion" );

        // 위젯 원소는 이름이 위젯 형식 이름이라 이름 대신 받는 함수 줄로 고른다. 루트 위젯은 하나다.
        using Element                          = XMLElementRow<Internal::ParseContext>;
        static constexpr Element kRootWidget   = Element::accepting<&Internal::ParseContext::parseRootWidget>( &Internal::isWidgetName ).once();
        static constexpr Element kArrElement[] = {
            Element::of<&Internal::ParseContext::parseScreenDesc>( Internal::kScreenDescElement ).once(),
            Element::of<&Internal::ParseContext::parseStyleSheetList>( Internal::kStyleSheetListElement ),
            Element::of<&Internal::ParseContext::parseAnimationList>( Internal::kAnimationListElement ),
            kRootWidget,
        };
        (void)XMLElementReadResult::readChildren( context, root, issues, kArrElement, context._source ); // 오류는 모두 issues 에 있다
        if ( kRootWidget.findFrom( root.findChild() ).isValid() == false )
            context.fail( issues, root, "UIDocument has no root widget" );
        if ( issues.hasError() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the UI document is invalid", issues.joinMessages() } );

        outAsset = std::move( asset );
        return {};
    }

    unique_ptr<Widget> UIDocumentAsset::createWidget( const TypeInfo& type )
    {
        // `Widget` 이 첫 기반(단일 상속 연쇄)이므로 블록 시작이 곧 `Widget*` 이다.
        static const hashed_string s_ctor( "$ctor" );
        const bool                 bNotConstructibleWidget = type.canConstruct() == false || type._size == 0 || type.isDerivedFrom( Widget::StaticType() ) == false;
        if ( bNotConstructibleWidget )
            return {};
        const FunctionInfo* pCtor = type.findMethod( s_ctor );
        if ( pCtor == nullptr || pCtor->_invoker.isBound() == false )
            return {};
        // 블록은 생성자를 부르는 동안만 `MemoryBlock` 이 쥐고, 다 만든 위젯은 `unique_ptr<Widget>` 이 소유한다(가상 소멸자 · `Memory::free` 짝).
        MemoryBlock block = MemoryBlock::allocate( type._size );
        (void)pCtor->_invoker( block.get(), TaskArgs{} );
        return unique_ptr<Widget>( static_cast<Widget*>( block.release() ) );
    }

    expected<unique_ptr<Widget>> UIDocumentAsset::instantiate( UIDocumentCacheSubsystem& cache, const AssetTagSet& tagOverride, vector<UIBindingDef>& outListBinding,
                                                               uint32 parentDepth ) const
    {
        if ( _listNode.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the UI document cannot be built", XMLDocument::makeSourceError( _path, 0, "document has no root widget" ) } );
        const size_t                                bindingStart = outListBinding.size();
        string                                      reason; // 위젯을 만드는 깊은 곳(조각 · 필드 읽기)이 `경로:줄: 까닭` 을 적는다
        UIDocumentAssetInternal::InstantiateContext context{ &cache, &tagOverride, vector<string>{ _path }, &outListBinding, &reason };
        unique_ptr<Widget>                          root = context.instantiateNode( *this, 0, string{}, parentDepth + 1 );
        if ( root == nullptr )
        {
            outListBinding.resize( bindingStart );
            return unexpected( Error{ ErrorKind::InvalidArgument, "the UI document cannot be built", reason } );
        }
        return root;
    }
} // namespace sw

namespace sw
{
    SW_ASSET_TYPE( UIDocumentAsset, UIDocumentAsset::kAssetType );
} // namespace sw
