#include "pch.h"

#include "Editor/Base/Workspace/Asset/ReflectedXMLDocument.h"

#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct ReflectedXMLDocumentInternal
        {
            /** @brief 원소 글 @p elementText 의 줄마다 앞에 @p indent 를 둡니다(첫 줄은 이미 그 자리에 선다). */
            static string indentLines( string_view elementText, string_view indent )
            {
                string result;
                for ( const utf8 letter : StringUtil::trim( elementText ) )
                {
                    if ( letter == '\r' )
                        continue;
                    result += letter;
                    if ( letter == '\n' )
                        result += indent;
                }
                return result;
            }

            static const CatalogXMLElement* findList( const CatalogXMLText& parsed, string_view listName )
            {
                return parsed.isParsed() ? parsed.findChild( parsed.getElement( parsed.getRootIndex() ), listName ) : nullptr;
            }

            /** @brief 목록 @p listName 에서 열쇠 속성 @p keyAttribute 가 @p key 인 원소입니다. 없으면 nullptr 입니다. */
            static const CatalogXMLElement* findByKey( const CatalogXMLText& parsed, string_view listName, string_view keyAttribute, string_view key )
            {
                const CatalogXMLElement* pList = findList( parsed, listName );
                if ( pList == nullptr )
                    return nullptr;
                for ( const int32 itemIndex : pList->_listChild )
                {
                    const CatalogXMLElement& item = parsed.getElement( itemIndex );
                    if ( item.getAttributeValue( keyAttribute ) == key )
                        return &item;
                }
                return nullptr;
            }

            /** @brief 원문에 목록 @p listName 이 없으면 빈 목록을 루트 끝에 더합니다. 더하지 못하면 false 입니다. */
            [[nodiscard]] static bool ensureList( CatalogXMLSource& inoutSource, string_view listName )
            {
                const CatalogXMLText& parsed = inoutSource.getParsed();
                if ( findList( parsed, listName ) != nullptr )
                    return true;
                return inoutSource.accept( CatalogXMLText::appendChildElement( inoutSource.getText(), parsed.getElement( parsed.getRootIndex() ), parsed.getElements(), listName, {} ) ).has_value();
            }

            /** @brief 원소 @p target 의 프로퍼티 @p pName 을 @p sourceRoot 의 속성 · 자식으로 쓴 원문입니다. @p sourceRoot 에 없으면 적힌 것을 뺍니다. 뺄 것도 없으면 @p source 의 글 그대로입니다. */
            static expected<string> writeProperty( const CatalogXMLSource& source, const CatalogXMLElement& target, const XMLNode& sourceRoot, const utf8* pName )
            {
                const string_view        text          = source.getText();
                const CatalogXMLText&    parsed        = source.getParsed();
                const CatalogXMLElement* pWrittenChild = parsed.findChild( target, pName );
                const bool               bWrittenValue = target.findAttribute( pName ).has_value();
                const utf8*              pValue        = sourceRoot.findAttribute( pName );
                const XMLNode            child         = sourceRoot.findChild( pName );
                expected<string>         edited{ string( text ) };
                if ( pValue != nullptr )
                {
                    edited = CatalogXMLText::setAttributeValue( text, target, pName, pValue );
                }
                else if ( child.isValid() && pWrittenChild != nullptr )
                {
                    edited = CatalogXMLText::replaceElement( text, *pWrittenChild, indentLines( child.toString(), CatalogXMLText::readLineIndent( text, pWrittenChild->_begin ) ) );
                }
                else if ( child.isValid() )
                {
                    string indent = CatalogXMLText::readLineIndent( text, target._begin );
                    indent += '\t';
                    edited = CatalogXMLText::appendChildText( text, target, parsed.getElements(), indentLines( child.toString(), indent ) );
                }
                else if ( bWrittenValue )
                {
                    edited = CatalogXMLText::removeAttribute( text, target, pName );
                }
                else if ( pWrittenChild != nullptr )
                {
                    edited = CatalogXMLText::removeElement( text, *pWrittenChild );
                }
                return edited;
            }

            /** @brief 목록의 어느 원소와도 겹치지 않는 열쇠(`<열쇠>_copy` …)입니다. */
            static string makeUniqueKey( const CatalogXMLText& parsed, string_view listName, string_view keyAttribute, string_view key )
            {
                string newKey{ key };
                do
                {
                    newKey += "_copy";
                } while ( findByKey( parsed, listName, keyAttribute, newKey ) != nullptr );
                return newKey;
            }

            /** @brief 글이 같은 속성이거나 같은 자식이면 true 입니다(둘 다 없으면 같다). */
            static bool isSameProperty( const XMLNode& lhs, const XMLNode& rhs, const utf8* pName )
            {
                const utf8* pLeft  = lhs.findAttribute( pName );
                const utf8* pRight = rhs.findAttribute( pName );
                if ( pLeft != nullptr || pRight != nullptr )
                    return pLeft != nullptr && pRight != nullptr && StringUtil::equals( pLeft, pRight );
                const XMLNode leftChild  = lhs.findChild( pName );
                const XMLNode rightChild = rhs.findChild( pName );
                if ( leftChild.isValid() == false || rightChild.isValid() == false )
                    return leftChild.isValid() == rightChild.isValid();
                return leftChild.toString() == rightChild.toString();
            }
        };
    } // namespace

    ReflectedXMLDocument::ReflectedXMLDocument()
        : _pType{ nullptr }
        , _pSchema{}
        , _pEditRecorder{ nullptr }
        , _instance{}
        , _source{}
        , _parent{}
        , _flat{}
        , _sourceID{}
        , _baseID{}
    {
    }

    expected<void> ReflectedXMLDocument::load( const TypeInfo& type, string_view text, string_view sourceID )
    {
        // 새 칸에 읽고 다 읽었을 때만 바꾼다. 편집 알림 창구(`_pEditRecorder`)는 패널 것이라 기본값 문서(`StagedRead`) 대신 칸마다 옮긴다.
        CatalogXMLSource     source;
        const expected<void> parsed = source.assign( string( text ) );
        if ( parsed.has_value() == false )
            return unexpected( parsed.error() );
        string           baseID     = DataInheritance::findBasePath( source.getText() );
        const bool       bInherited = baseID.empty() == false;
        CatalogXMLSource parent;
        if ( bInherited )
        {
            string                     parentText;
            string                     parentFlat;
            DataInheritanceAssetSource parentFiles;
            const ReflectedInstance    parentInstance = parentFiles.readText( baseID, parentText ) ? readFlattened( type, parentText, baseID, parentFlat ) : ReflectedInstance{};
            if ( parent.assign( parentInstance.isValid() ? XMLSerializer::serialize( parentInstance.get(), type ) : string{} ).has_value() == false )
                return unexpected( Error{ Error::Type::NotFound, "the parent document could not be read - see the log", baseID } );
        }
        CatalogXMLSource  flat;
        ReflectedInstance instance = readInstance( type, bInherited, source.getText(), sourceID, flat );
        if ( instance.isValid() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the document could not be read as its type - see the log", type._name.view() } );
        _pType    = &type;
        _pSchema  = make_shared<const DataInheritanceSchema>( DataInheritanceSchema::makeFromType( type ) );
        _instance = std::move( instance );
        _source   = std::move( source );
        _parent   = std::move( parent );
        _flat     = std::move( flat );
        _sourceID = string( sourceID );
        _baseID   = std::move( baseID );
        return {};
    }

    void ReflectedXMLDocument::clear()
    {
        _pType = nullptr;
        _pSchema.reset();
        _instance.reset();
        _source = CatalogXMLSource{};
        _parent = CatalogXMLSource{};
        _flat   = CatalogXMLSource{};
        _sourceID.clear();
        _baseID.clear();
    }

    bool ReflectedXMLDocument::saveToFile( AssetWriter& writer, const DiskPath& path ) const
    {
        if ( isEditable() == false || path.empty() )
        {
            SW_LOG_WARNING_ID( "ReflectedXMLDocument.SaveRefused", "Not saved - '%#' has no open edit copy (it could not be read or opened)", path.str() );
            return false;
        }
        return writer.writeText( path, _source.getText() ) == AssetWriteResult::Written;
    }

    ReflectedInstance ReflectedXMLDocument::readInstance( const TypeInfo& type, bool bInherited, string_view text, string_view sourceID, CatalogXMLSource& outFlat )
    {
        if ( bInherited )
        {
            string            flatText;
            ReflectedInstance flattened = readFlattened( type, text, sourceID, flatText );
            if ( flattened.isValid() && outFlat.assign( std::move( flatText ) ).has_value() == false )
                flattened.reset();
            return flattened;
        }
        ReflectedInstance fresh = ReflectedInstance::create( type );
        if ( fresh.isValid() && XMLSerializer::deserialize( fresh.get(), type, text ).isRead() == false )
            fresh.reset();
        return fresh;
    }

    ReflectedInstance ReflectedXMLDocument::readFlattened( const TypeInfo& type, string_view text, string_view sourceID, string& outFlat )
    {
        DataInheritanceAssetSource source;
        ReflectedInstance          fresh       = ReflectedInstance::create( type );
        const bool                 bReadFailed = fresh.isValid() && ( DataInheritance::flatten( text, sourceID, DataInheritanceSchema::makeFromType( type ), source, outFlat ) == false ||
                                                                      XMLSerializer::deserialize( fresh.get(), type, outFlat ).isRead() == false );
        if ( bReadFailed )
            fresh.reset();
        return fresh;
    }

    bool ReflectedXMLDocument::applyText( string_view text )
    {
        if ( _pType == nullptr )
            return false;
        // 다 읽은 뒤에만 바꾼다(`acceptText` 와 같다). 읽다 만 원문을 들면 되돌리기 위치와 문서가 어긋난다.
        CatalogXMLSource source;
        if ( source.assign( string( text ) ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "ReflectedXMLDocument.UndoTextUnreadable", "Undo text of '%#' could not be read - the document is left as it was", _sourceID.c_str() );
            return false;
        }
        CatalogXMLSource  flat;
        ReflectedInstance instance = readInstance( *_pType, isInherited(), source.getText(), _sourceID, flat );
        if ( instance.isValid() == false )
        {
            SW_LOG_ERROR_ID( "ReflectedXMLDocument.UndoTextNotApplied", "Undo text of '%#' could not be applied - the document is left as it was", _sourceID.c_str() );
            return false;
        }
        _source   = std::move( source );
        _flat     = std::move( flat );
        _instance = std::move( instance );
        return true;
    }

    expected<bool> ReflectedXMLDocument::acceptText( expected<string> text, bool bReload )
    {
        if ( text.has_value() == false )
            return unexpected( text.error() );
        if ( *text == _source.getText() )
            return false;
        CatalogXMLSource     source;
        const expected<void> parsed = source.assign( std::move( *text ) );
        if ( parsed.has_value() == false )
            return unexpected( parsed.error() );
        if ( bReload || isInherited() ) // 물려받은 문서는 새 원문이 부모 위에 펼쳐지는지까지 본다
        {
            CatalogXMLSource  flat;
            ReflectedInstance fresh = readInstance( *_pType, isInherited(), source.getText(), _sourceID, flat );
            if ( fresh.isValid() == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "the edited text cannot be read as its type - see the log", _pType->_name.view() } );
            if ( bReload )
                _instance = std::move( fresh );
            _flat = std::move( flat );
        }
        _source = std::move( source );
        return true;
    }

    const CatalogXMLElement* ReflectedXMLDocument::findItem( string_view listName, uint32 index ) const
    {
        using Internal = ReflectedXMLDocumentInternal;
        if ( isInherited() )
        {
            const string_view key = findItemKey( listName, index );
            return key.empty() ? nullptr : Internal::findByKey( _source.getParsed(), listName, findKeyAttribute( listName ), key );
        }
        const CatalogXMLElement* pList = Internal::findList( _source.getParsed(), listName );
        return pList != nullptr && index < pList->_listChild.size() ? &_source.getParsed().getElement( pList->_listChild[index] ) : nullptr;
    }

    string_view ReflectedXMLDocument::findKeyAttribute( string_view listName ) const
    {
        const DataInheritanceSchema* pField = _pSchema->findField( listName );
        return pField != nullptr ? string_view{ pField->_keyAttribute } : string_view{};
    }

    string_view ReflectedXMLDocument::findItemKey( string_view listName, uint32 index ) const
    {
        const CatalogXMLElement* pList        = ReflectedXMLDocumentInternal::findList( _flat.getParsed(), listName );
        const string_view        keyAttribute = pList != nullptr ? findKeyAttribute( listName ) : string_view{};
        if ( keyAttribute.empty() || index >= pList->_listChild.size() )
            return {};
        return _flat.getParsed().getElement( pList->_listChild[index] ).getAttributeValue( keyAttribute );
    }

    const CatalogXMLElement* ReflectedXMLDocument::findParentItem( string_view listName, string_view key ) const
    {
        return key.empty() ? nullptr : ReflectedXMLDocumentInternal::findByKey( _parent.getParsed(), listName, findKeyAttribute( listName ), key );
    }

    bool ReflectedXMLDocument::isInheritedItem( string_view listName, uint32 index ) const
    {
        return isInherited() && findParentItem( listName, findItemKey( listName, index ) ) != nullptr;
    }

    hashed_string ReflectedXMLDocument::findHiddenProperty( string_view listName, optional<uint32> selected ) const
    {
        return selected.has_value() && isInheritedItem( listName, *selected ) ? hashed_string( findKeyAttribute( listName ) ) : hashed_string{};
    }

    expected<bool> ReflectedXMLDocument::writeInheritedProperty( string_view listName, string_view key, const CatalogXMLElement& parentItem, string_view itemText, const TypeInfo& itemType,
                                                                 const PropertyInfo& property )
    {
        using Internal                 = ReflectedXMLDocumentInternal;
        const string_view keyAttribute = findKeyAttribute( listName );
        const utf8*       pName        = property._name.c_str();
        if ( keyAttribute == string_view{ pName } ) // 열쇠를 바꾸면 다른 원소다(그리드가 감춘다 — `isInheritedItem`)
            return unexpected( Error{ Error::Type::Unsupported, "the key of an inherited item cannot be changed", key } );
        string               deltaText;
        const expected<void> made = AssetSaveUtil::makeCheckedDelta( itemText, _parent.getElementText( parentItem ), DataInheritanceSchema::makeFromType( itemType ), {}, nullptr, deltaText );
        if ( made.has_value() == false )
            return unexpected( made.error() );
        XMLDocument delta;
        if ( delta.parse( deltaText ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the difference from the parent cannot be parsed", key } );
        const XMLNode deltaRoot = delta.getRoot();

        CatalogXMLSource         edited  = _source;
        const CatalogXMLElement* pTarget = Internal::findByKey( edited.getParsed(), listName, keyAttribute, key );
        if ( pTarget == nullptr )
        {
            if ( deltaRoot.findAttribute( pName ) == nullptr && deltaRoot.findChild( pName ).isValid() == false )
                return false; // 부모와 같고 적혀 있지도 않다
            if ( Internal::ensureList( edited, listName ) == false )
                return unexpected( Error{ Error::Type::NotFound, "the list cannot be added to the document", listName } );
            const CatalogXMLElement& list  = *Internal::findList( edited.getParsed(), listName );
            const expected<void>     added = edited.accept( CatalogXMLText::appendChildElement( edited.getText(), list, edited.getParsed().getElements(), parentItem._name,
                                                                                                {
                                                                                                    CatalogXMLNewAttribute{ string( keyAttribute ), string( key ) }
            } ) );
            if ( added.has_value() == false )
                return unexpected( added.error() );
            pTarget = Internal::findByKey( edited.getParsed(), listName, keyAttribute, key );
            if ( pTarget == nullptr )
                return unexpected( Error{ Error::Type::NotFound, "the added item is not in the document", key } );
        }
        return acceptText( Internal::writeProperty( edited, *pTarget, deltaRoot, pName ), false );
    }

    expected<bool> ReflectedXMLDocument::writeItemProperty( string_view listName, uint32 index, const void* pItem, const TypeInfo& itemType, const PropertyInfo& property )
    {
        using Internal = ReflectedXMLDocumentInternal;
        if ( isEditable() == false || pItem == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "no open document or no item to write" } );
        const utf8*              pName       = property._name.c_str();
        const string             itemText    = XMLSerializer::serialize( pItem, itemType );
        const string             key         = isInherited() ? string( findItemKey( listName, index ) ) : string{};
        const CatalogXMLElement* pParentItem = findParentItem( listName, key );
        const CatalogXMLElement* pTarget     = findItem( listName, index );
        const bool               bReplaces   = pTarget != nullptr && pTarget->getAttributeValue( DataInheritance::kOpAttribute ) == string_view{ DataInheritance::kOpReplace };
        if ( pParentItem != nullptr && bReplaces == false )
            return writeInheritedProperty( listName, key, *pParentItem, itemText, itemType, property );
        if ( pTarget == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "the item is not in the document", listName } );
        const ReflectedInstance defaults = ReflectedInstance::create( itemType );
        XMLDocument             itemDocument;
        XMLDocument             defaultDocument;
        const bool              bBothParsed = defaults.isValid() && itemDocument.parse( itemText ) && defaultDocument.parse( XMLSerializer::serialize( defaults.get(), itemType ) );
        if ( bBothParsed == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the item cannot be written as its type", itemType._name.view() } );
        // 적혀 있지 않고 기본값이면 적을 것이 없다.
        const bool bWritten = _source.getParsed().findChild( *pTarget, pName ) != nullptr || pTarget->findAttribute( pName ).has_value();
        if ( bWritten == false && Internal::isSameProperty( itemDocument.getRoot(), defaultDocument.getRoot(), pName ) )
            return false;
        return acceptText( Internal::writeProperty( _source, *pTarget, itemDocument.getRoot(), pName ), false ); // 인스턴스는 그리드가 이미 고쳤다
    }

    expected<bool> ReflectedXMLDocument::commitItemProperty( string_view listName, uint32 index, const void* pItem, const TypeInfo& itemType, const PropertyInfo& property )
    {
        const expected<bool> written = writeItemProperty( listName, index, pItem, itemType, property );
        const utf8*          pName   = property._name.c_str();
        if ( written.has_value() == false )
        {
            // 화면의 인스턴스는 이미 고쳐졌다. 알리지 않으면 저장한 파일에 그 값이 없다는 것을 아무도 모른다.
            SW_LOG_ERROR_ID( "ReflectedXMLDocument.EditNotWritten", "'%#' 의 %# 편집을 원문에 쓰지 못했습니다 - 저장해도 남지 않습니다: %#", _sourceID.c_str(), pName, written.error() );
            return written;
        }
        if ( *written )
        {
            StringBuilder<constant::buffer::kMax256> label;
            label.appendFormat( "Edit %#", pName );
            notifyEdited( label.view() );
        }
        return written;
    }

    bool ReflectedXMLDocument::duplicateItem( string_view listName, uint32 index )
    {
        using Internal = ReflectedXMLDocumentInternal;
        if ( isEditable() == false )
            return false;
        const string_view keyAttribute = findKeyAttribute( listName );
        CatalogXMLSource  edited       = _source;
        string            key;
        uint32            copyIndex = index + 1; // 복사본은 다음 형제다
        if ( isInherited() )
        {
            // 펼친 원소를 통째로 이 파일의 새 원소로 적고 자리만 원본 뒤로 옮긴다 — 부모에 없는 열쇠라 합쳐지지 않는다.
            key                                 = string( findItemKey( listName, index ) );
            const CatalogXMLElement* pItem      = Internal::findByKey( _flat.getParsed(), listName, keyAttribute, key );
            const bool               bListReady = key.empty() == false && pItem != nullptr && Internal::ensureList( edited, listName );
            if ( bListReady == false )
                return false;
            const CatalogXMLElement& list = *Internal::findList( edited.getParsed(), listName );
            copyIndex                     = static_cast<uint32>( list._listChild.size() ); // 이 파일의 목록 끝
            string indent                 = CatalogXMLText::readLineIndent( edited.getText(), list._begin );
            indent += '\t';
            if ( edited.accept( CatalogXMLText::appendChildText( edited.getText(), list, edited.getParsed().getElements(), Internal::indentLines( _flat.getElementText( *pItem ), indent ) ) ).has_value() == false )
                return false;
            const CatalogXMLElement& copied = edited.getParsed().getElement( Internal::findList( edited.getParsed(), listName )->_listChild[copyIndex] );
            if ( edited.accept( CatalogXMLText::setAttributeValue( edited.getText(), copied, DataInheritance::kAfterAttribute, key ) ).has_value() == false )
                return false;
        }
        else
        {
            const CatalogXMLElement* pTarget = findItem( listName, index );
            if ( pTarget == nullptr || edited.accept( CatalogXMLText::duplicateElement( _source.getText(), *pTarget ) ).has_value() == false )
                return false;
            key = string( pTarget->getAttributeValue( keyAttribute ) );
        }
        // 복사본의 열쇠를 겹치지 않게 바꾼다 — 같은 열쇠 둘은 로더가 거절한다.
        const CatalogXMLElement* pList   = Internal::findList( edited.getParsed(), listName );
        const bool               bCopied = pList != nullptr && copyIndex < pList->_listChild.size();
        if ( key.empty() || bCopied == false )
            return false;
        const string newKey = Internal::makeUniqueKey( isInherited() ? _flat.getParsed() : edited.getParsed(), listName, keyAttribute, key );
        if ( acceptText( CatalogXMLText::setAttributeValue( edited.getText(), edited.getParsed().getElement( pList->_listChild[copyIndex] ), keyAttribute, newKey ), true ).value_or( false ) == false )
            return false;
        notifyEdited( "Duplicate Item" );
        return true;
    }

    bool ReflectedXMLDocument::removeItem( string_view listName, uint32 index )
    {
        using Internal = ReflectedXMLDocumentInternal;
        if ( isEditable() == false )
            return false;
        const CatalogXMLElement* pTarget     = findItem( listName, index );
        const string             key         = isInherited() ? string( findItemKey( listName, index ) ) : string{};
        const CatalogXMLElement* pParentItem = findParentItem( listName, key );
        if ( pTarget == nullptr && pParentItem == nullptr )
            return false;
        CatalogXMLSource edited = _source;
        if ( pTarget != nullptr && edited.accept( CatalogXMLText::removeElement( _source.getText(), *pTarget ) ).has_value() == false )
            return false;
        if ( pParentItem != nullptr ) // 부모의 원소는 지운다고 적는다
        {
            if ( Internal::ensureList( edited, listName ) == false )
                return false;
            const CatalogXMLElement& list  = *Internal::findList( edited.getParsed(), listName );
            const expected<void>     added = edited.accept( CatalogXMLText::appendChildElement( edited.getText(), list, edited.getParsed().getElements(), pParentItem->_name,
                                                                                                {
                                                                                                    CatalogXMLNewAttribute{string( findKeyAttribute( listName ) ),                        key},
                                                                                                    CatalogXMLNewAttribute{         DataInheritance::kOpAttribute, DataInheritance::kOpRemove}
            } ) );
            if ( added.has_value() == false )
                return false;
        }
        if ( acceptText( edited.getText(), true ).value_or( false ) == false )
            return false;
        notifyEdited( "Remove Item" );
        return true;
    }

    void ReflectedXMLDocument::notifyEdited( string_view label ) const
    {
        SW_ASSERT( _pEditRecorder != nullptr );
        _pEditRecorder->notifyEdited( label );
    }
} // namespace sw::editor
