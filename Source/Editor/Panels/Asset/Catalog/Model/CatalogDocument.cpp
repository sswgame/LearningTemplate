#include "pch.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDocument.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/EditorNaming.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogChildDraft.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

namespace sw::editor
{
    namespace
    {
        struct CatalogDocumentInternal
        {
            static const CatalogDocument::Group* findGroup( const vector<CatalogDocument::Group>& listGroup, string_view name )
            {
                for ( const CatalogDocument::Group& group : listGroup )
                {
                    if ( string_view( group._name ) == name )
                        return &group;
                }
                return nullptr;
            }

            /** @brief @p base 가 표의 @p column 칸에 없으면 그대로, 있으면 `<base>_2`, `<base>_3` … 입니다. */
            static string makeUniqueValue( const CatalogDocument& document, const CatalogDocument::Group& group, string_view column, string_view base )
            {
                const auto isTaken = [&document, &group, column]( string_view candidate )
                {
                    for ( const int32 rowIndex : group._listRow )
                    {
                        const string* pValue = document.findCellValue( rowIndex, column );
                        if ( pValue != nullptr && string_view( *pValue ) == candidate )
                            return true;
                    }
                    return false;
                };
                return EditorNaming::makeUnique( base, "_", isTaken );
            }

            /** @brief 표에서 두 행이 같이 쓰는 첫 id(규칙 표가 선언한 열쇠 칸 @p pKey 의 값)입니다. 열쇠가 없거나 겹침이 없으면 빈 글입니다. */
            static string findDuplicateID( const CatalogDocument& document, const CatalogDocument::Group& group, const string* pKey )
            {
                if ( pKey == nullptr )
                    return string();
                // 행마다 앞 값들을 훑으면 그룹의 행 수의 제곱이다(원문을 고칠 때마다 돈다). 값은 문서가 든 글이라 복사하지 않는다.
                unordered_set<string_view> uniqueValue;
                uniqueValue.reserve( group._listRow.size() );
                for ( const int32 rowIndex : group._listRow )
                {
                    const string* pValue    = document.findCellValue( rowIndex, *pKey );
                    const bool    bHasValue = pValue != nullptr && pValue->empty() == false;
                    if ( bHasValue && uniqueValue.insert( string_view{ *pValue } ).second == false )
                        return *pValue;
                }
                return string();
            }

            static CatalogChildPath makeOwnerPath( const CatalogChildPath& path )
            {
                CatalogChildPath ownerPath = path;
                ownerPath.pop_back();
                return ownerPath;
            }

            /** @brief 원소에 열쇠 말고 적은 것이 없으면 true 입니다. 작업 칸(`_before` 등)도 적은 것이다. */
            static bool isEmptyWritten( const CatalogXMLElement& element, const string& keyAttribute )
            {
                if ( element._listChild.empty() == false )
                    return false;
                for ( const CatalogXMLElement::Attribute& attribute : element._listAttribute )
                {
                    if ( attribute._name != keyAttribute )
                        return false;
                }
                return true;
            }

            /** @brief 부모에 있는 원소가 적은 것 없이 비었으면 위로 올라가며 지웁니다 — 저장은 부모와 다른 칸만 쓴다. 이 항목이 더한 원소는 비어도 남긴다. */
            [[nodiscard]] static bool pruneEmpty( CatalogChildDraft& inoutDraft, const XMLNode& parentEntry, const CatalogChildPath& path )
            {
                CatalogChildPath prefix = path;
                while ( prefix.empty() == false )
                {
                    const optional<int32> index = inoutDraft.find( prefix );
                    if ( index.has_value() )
                    {
                        const bool bInParent = parentEntry.isValid() && CatalogInheritanceView::findByPath( parentEntry, prefix ).isValid();
                        if ( isEmptyWritten( inoutDraft.get( *index ), prefix.back()._keyAttribute ) == false || bInParent == false )
                            return true;
                        if ( inoutDraft.removeElement( *index ) == false )
                            return false;
                    }
                    prefix.pop_back();
                }
                return true;
            }

            /** @brief 규칙에 없는 칸에 적은 원소가 부모와 같으면 true 입니다(칸 값만 본다. 자식이 있으면 같다고 보지 않는다). */
            static bool isGroupSameAsParent( const CatalogChildDraft& draft, int32 ownerIndex, const XMLNode& parentOwner, const string& name )
            {
                if ( parentOwner.isValid() == false )
                    return false;
                XMLNode parentChild = parentOwner.findChild( name.c_str() );
                for ( const int32 childIndex : draft.get( ownerIndex )._listChild )
                {
                    const CatalogXMLElement& written = draft.get( childIndex );
                    if ( written._name != name )
                        continue;
                    const bool bLeafInBoth = parentChild.isValid() && written._listChild.empty() && parentChild.findChild().isValid() == false;
                    if ( bLeafInBoth == false )
                        return false;
                    size_t parentCount = 0;
                    for ( XMLNode::Attribute attribute = parentChild.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                    {
                        ++parentCount;
                        const optional<uint32> writtenAttribute = written.findAttribute( attribute.getName() );
                        if ( writtenAttribute.has_value() == false || string_view( written._listAttribute[*writtenAttribute]._value ) != string_view( attribute.getValue() ) )
                            return false;
                    }
                    if ( parentCount != written._listAttribute.size() )
                        return false;
                    parentChild = parentChild.findNextSibling( name.c_str() );
                }
                return parentChild.isValid() == false;
            }
        };
    } // namespace

    CatalogDocument::CatalogDocument( CommandStack& stack, InteractionDelegate readInteraction )
        : _text{}
        , _state{ stack }
        , _error{}
        , _parsed{}
        , _listGroup{}
        , _inheritance{}
        , _onUndoApplied{}
        , _generation{ 0 }
    {
        _state.bind( SW_DELEGATE_LAMBDA( Delegate<string()>, [this]()
        { return _text; } ),
                     SW_DELEGATE_LAMBDA( Delegate<bool( const string& )>, [this]( const string& snapshot )
        {
            assignText( snapshot ); // 깨진 원문도 문서 상태다(오류를 보이며 고친다) — 받은 글을 그대로 들었으면 적용한 것이다
            return true;
        } ),
                     std::move( readInteraction ) );
    }

    bool CatalogDocument::load( string_view text )
    {
        _text = string( text );
        _state.reset( _text );
        _inheritance.clearParentFiles();
        rebuildFromText();
        return _parsed.isParsed();
    }

    void CatalogDocument::assignText( string_view text )
    {
        _text = string( text );
        rebuildFromText();
        if ( _onUndoApplied.isBound() )
            _onUndoApplied();
    }

    void CatalogDocument::applyText( string_view text )
    {
        const bool bChanged = text != string_view( _text );
        assignText( text );
        if ( bChanged == false )
            return;
        _state.markUnsaved(); // 새 단계로 간다. 지금 단계를 바로 저장 지점으로 삼으면 그 단계로 다시 온 다른 글이 깨끗해 보인다
        if ( _text == _state.getSaved() )
            _state.markSaved( _text );
    }

    void CatalogDocument::markSaved()
    {
        _state.markSaved( _text );
        _inheritance.clearParentFiles(); // 저장한 것이 다른 파일의 부모일 수 있다
    }

    void CatalogDocument::revert()
    {
        if ( isUnsaved() == false )
            return;
        (void)_state.getEditRecorder().edit( "Revert", [this]
        {
            _text = _state.getSaved();
            rebuildFromText();
            return true;
        } );
        _state.markSaved( _text ); // 저장한 글로 돌아왔다. 되돌리면 그 전 판이라 다시 미저장이다
    }

    void CatalogDocument::replaceSavedText( string_view text )
    {
        (void)_state.getEditRecorder().edit( "Reload", [this, text]
        {
            _text = string( text );
            _inheritance.clearParentFiles();
            rebuildFromText();
            return true;
        } );
        _state.markSaved( _text );
    }

    uint32 CatalogDocument::countRows() const
    {
        uint32 rowCount = 0;
        for ( const Group& group : _listGroup )
        {
            rowCount += static_cast<uint32>( group._listRow.size() );
        }
        return rowCount;
    }

    string CatalogDocument::getRootName() const
    {
        if ( _parsed.isParsed() == false )
            return string();
        return _parsed.getElement( _parsed.getRootIndex() )._name;
    }

    const string* CatalogDocument::findCellValue( int32 elementIndex, string_view column ) const
    {
        if ( _parsed.hasElement( elementIndex ) == false )
            return nullptr;
        return _parsed.getElement( elementIndex ).findAttributeValue( column );
    }

    const utf8* CatalogDocument::findInheritedValue( int32 elementIndex, string_view column ) const
    {
        if ( _parsed.isRowElement( elementIndex ) == false )
            return nullptr;
        return _inheritance.findInherited( _parsed.getElement( elementIndex ), column );
    }

    void CatalogDocument::collectChildSections( int32 elementIndex, vector<CatalogChildSection>& outListSection ) const
    {
        outListSection.clear();
        if ( canCreateVariant( elementIndex ) )
            _inheritance.collectChildSections( _parsed, elementIndex, outListSection );
    }

    bool CatalogDocument::canCreateVariant( int32 elementIndex ) const
    {
        if ( _parsed.isRowElement( elementIndex ) == false )
            return false;
        const CatalogXMLElement& row  = _parsed.getElement( elementIndex );
        const string*            pKey = _inheritance.findKeyAttribute( row._name );
        return pKey != nullptr && row.findAttribute( *pKey ).has_value();
    }

    void CatalogDocument::collectVisibleRows( const Group& group, string_view filter, vector<int32>& outListRow ) const
    {
        outListRow.clear();
        const EditorListFilter listFilter{ filter };
        if ( listFilter.isActive() == false )
        {
            outListRow = group._listRow;
            return;
        }
        for ( const int32 rowIndex : group._listRow )
        {
            for ( const CatalogXMLElement::Attribute& attribute : _parsed.getElement( rowIndex )._listAttribute )
            {
                if ( listFilter.matches( attribute._value ) )
                {
                    outListRow.push_back( rowIndex );
                    break;
                }
            }
        }
    }

    void CatalogVisibleRows::sync( const CatalogDocument& document, string_view filter )
    {
        const bool bSame = _pDocument == &document && _generation == document.getGeneration() && string_view{ _filter } == filter;
        if ( bSame )
            return;
        _pDocument                                      = &document;
        _generation                                     = document.getGeneration();
        _filter                                         = string{ filter };
        const vector<CatalogDocument::Group>& listGroup = document.getGroups();
        _listGroupRow.resize( listGroup.size() );
        for ( size_t groupIndex = 0; groupIndex < listGroup.size(); ++groupIndex )
        {
            document.collectVisibleRows( listGroup[groupIndex], filter, _listGroupRow[groupIndex] );
        }
    }

    void CatalogDocument::setError( const Error& error )
    {
        _error = StringUtil::toString( error );
    }

    bool CatalogDocument::validateElement( int32 elementIndex )
    {
        return _parsed.hasElement( elementIndex ) || failNotParsed();
    }

    void CatalogDocument::rebuildFromText()
    {
        ++_generation;
        _listGroup.clear();
        _error.clear();
        const expected<void> parsed = _parsed.parse( _text );
        if ( parsed.has_value() == false )
            setError( parsed.error() );
        _inheritance.rebuild( _text, _parsed );
        if ( parsed.has_value() == false )
            return;
        for ( const int32 rowIndex : _parsed.getRowIndices() )
        {
            const CatalogXMLElement& row    = _parsed.getElement( rowIndex );
            Group*                   pGroup = nullptr;
            for ( Group& group : _listGroup )
            {
                if ( group._name == row._name )
                {
                    pGroup = &group;
                    break;
                }
            }
            if ( pGroup == nullptr )
            {
                _listGroup.emplace_back();
                pGroup        = &_listGroup.back();
                pGroup->_name = row._name;
            }
            pGroup->_listRow.push_back( rowIndex );
            for ( const CatalogXMLElement::Attribute& attribute : row._listAttribute )
            {
                pGroup->_listColumn.push_back( attribute._name ); // 겹침은 아래서 한 번에 거른다(행마다 열을 훑으면 행 x 열 제곱이다)
            }
            _inheritance.collectInheritedColumns( row, pGroup->_listColumn ); // 물려받은 칸도 보이고 고칠 수 있어야 한다
        }
        for ( Group& group : _listGroup )
        {
            (void)VectorUtil::removeRepeated<unordered_set<string>>( group._listColumn );                                                // 처음 나온 순서를 지킨다
            group._duplicateID = CatalogDocumentInternal::findDuplicateID( *this, group, _inheritance.findKeyAttribute( group._name ) ); // 그리기마다 세면 행 수의 제곱이다 — 원문이 바뀔 때만 센다
        }
    }

    bool CatalogDocument::applyParsedText( string_view text )
    {
        CatalogXMLText       probe;
        const expected<void> parsed = probe.parse( text );
        if ( parsed.has_value() == false )
        {
            setError( parsed.error() ); // 원문 편집이 문서를 깨뜨리면 없던 일로 한다
            return false;
        }
        _text = string( text );
        rebuildFromText();
        return true;
    }

    bool CatalogDocument::applyEdit( const expected<string>& edited )
    {
        if ( edited.has_value() )
            return replaceTextChecked( string_view{ *edited } );
        setError( edited.error() );
        return false;
    }

    bool CatalogDocument::replaceTextChecked( string_view text )
    {
        return _state.getEditRecorder().edit( "Edit Catalog", [this, text]
        { return applyParsedText( text ); } );
    }

    bool CatalogDocument::failNotParsed()
    {
        _error = "the document is not parsed";
        return false;
    }

    bool CatalogDocument::setCell( int32 elementIndex, string_view column, string_view value )
    {
        if ( validateElement( elementIndex ) == false )
            return false;
        // 부모와 같은 값은 적지 않는다 — 부모를 고치면 따라가야 할 칸이 굳는다. 열쇠와 `_base` 는 항목 자신의 칸이라 물려받지 않는다.
        const CatalogXMLElement& target     = _parsed.getElement( elementIndex );
        const string*            pKey       = _inheritance.findKeyAttribute( target._name );
        const bool               bOwnColumn = column == AssetXMLFormat::kBaseAttribute || ( pKey != nullptr && column == string_view( *pKey ) );
        const utf8*              pInherited = bOwnColumn ? nullptr : findInheritedValue( elementIndex, column );
        if ( pInherited != nullptr && value == string_view( pInherited ) )
            return target.findAttribute( column ).has_value() ? unsetCell( elementIndex, column ) : true;
        return applyEdit( CatalogXMLText::setAttributeValue( _text, _parsed.getElement( elementIndex ), column, value ) );
    }

    bool CatalogDocument::canRevertToInherited( int32 elementIndex, string_view column ) const
    {
        if ( _parsed.isRowElement( elementIndex ) == false )
            return false;
        const CatalogXMLElement& row        = _parsed.getElement( elementIndex );
        const string*            pKey       = _inheritance.findKeyAttribute( row._name );
        const bool               bOwnColumn = column == AssetXMLFormat::kBaseAttribute || ( pKey != nullptr && column == string_view( *pKey ) );
        return bOwnColumn == false && row.findAttribute( AssetXMLFormat::kBaseAttribute ).has_value() && row.findAttribute( column ).has_value();
    }

    bool CatalogDocument::unsetCell( int32 elementIndex, string_view column )
    {
        if ( validateElement( elementIndex ) == false )
            return false;
        return applyEdit( CatalogXMLText::removeAttribute( _text, _parsed.getElement( elementIndex ), column ) );
    }

    bool CatalogDocument::addRow( string_view groupName )
    {
        using Internal = CatalogDocumentInternal;
        if ( _parsed.isParsed() == false )
            return failNotParsed();
        vector<CatalogXMLNewAttribute> listAttribute;
        const Group*                   pGroup  = Internal::findGroup( _listGroup, groupName );
        const string*                  pKey    = _inheritance.findKeyAttribute( groupName );
        bool                           bHasKey = false;
        if ( pGroup != nullptr )
        {
            for ( const string& column : pGroup->_listColumn )
            {
                const string* pLastValue = findCellValue( pGroup->_listRow.back(), column );
                const bool    bKey       = pKey != nullptr && column == *pKey;
                bHasKey                  = bHasKey || bKey;
                if ( bKey )
                    listAttribute.push_back( CatalogXMLNewAttribute{ column, Internal::makeUniqueValue( *this, *pGroup, column, "new" ) } );
                else if ( pLastValue != nullptr )
                    listAttribute.push_back( CatalogXMLNewAttribute{ column, *pLastValue } );
            }
        }
        // 열쇠는 규칙 표의 선언만 채운다. 선언이 없는 종류의 첫 행은 칸 없이 시작한다(칸 이름으로 id 를 짐작하지 않는다).
        if ( pKey != nullptr && bHasKey == false )
            listAttribute.insert( listAttribute.begin(), CatalogXMLNewAttribute{ *pKey, pGroup != nullptr ? Internal::makeUniqueValue( *this, *pGroup, *pKey, "new" ) : string( "new" ) } );
        return applyEdit( CatalogXMLText::appendChildElement( _text, _parsed.getElement( _parsed.getRootIndex() ), _parsed.getElements(), groupName, listAttribute ) );
    }

    bool CatalogDocument::addChild( int32 parentIndex, string_view name, const vector<CatalogXMLNewAttribute>& listAttribute )
    {
        if ( validateElement( parentIndex ) == false )
            return false;
        return applyEdit( CatalogXMLText::appendChildElement( _text, _parsed.getElement( parentIndex ), _parsed.getElements(), name, listAttribute ) );
    }

    bool CatalogDocument::removeRow( int32 elementIndex )
    {
        if ( validateElement( elementIndex ) == false )
            return false;
        return applyEdit( CatalogXMLText::removeElement( _text, _parsed.getElement( elementIndex ) ) );
    }

    bool CatalogDocument::duplicateRow( int32 elementIndex )
    {
        using Internal = CatalogDocumentInternal;
        if ( validateElement( elementIndex ) == false )
            return false;
        const CatalogXMLElement& original = _parsed.getElement( elementIndex );
        const Group*             pGroup   = Internal::findGroup( _listGroup, original._name );
        if ( pGroup == nullptr || original._parent != _parsed.getRootIndex() )
        {
            _error = "only a table row can be duplicated";
            return false;
        }
        expected<string> duplicated = CatalogXMLText::duplicateElement( _text, original );
        if ( duplicated.has_value() == false )
        {
            setError( duplicated.error() );
            return false;
        }
        string edited = std::move( *duplicated );
        // 복사본의 열쇠 칸(규칙 표의 선언)만 겹치지 않게 바꾼다. 이름 칸은 겹쳐도 로더가 받는다. 복사본은 원본의 다음 형제다(원본의 인덱스는 그대로다).
        const string*          pKey     = _inheritance.findKeyAttribute( original._name );
        const optional<uint32> keyIndex = pKey != nullptr ? original.findAttribute( *pKey ) : nullopt;
        if ( keyIndex.has_value() == false )
            return replaceTextChecked( edited );
        CatalogXMLText       draft;
        const expected<void> draftParsed = draft.parse( edited );
        if ( draftParsed.has_value() == false )
        {
            setError( draftParsed.error() );
            return false;
        }
        const vector<int32>& listRow = draft.getRowIndices();
        optional<int32>      copyIndex;
        for ( size_t rowPosition = 0; rowPosition + 1 < listRow.size(); ++rowPosition )
        {
            if ( listRow[rowPosition] == elementIndex )
                copyIndex = listRow[rowPosition + 1];
        }
        if ( copyIndex.has_value() == false )
        {
            _error = "the duplicated row was not found after the original";
            return false;
        }
        StringBuilder<constant::buffer::kMax256> copyBase; // 파일에 저장되는 id 의 바탕이라 자르지 않는다
        copyBase.appendFormat( "%#_copy", original._listAttribute[*keyIndex]._value );
        const string           copiedValue = Internal::makeUniqueValue( *this, *pGroup, *pKey, copyBase.view() );
        const expected<string> editedAgain = CatalogXMLText::setAttributeValue( edited, draft.getElement( *copyIndex ), *pKey, copiedValue );
        if ( editedAgain.has_value() == false )
        {
            setError( editedAgain.error() );
            return false;
        }
        return replaceTextChecked( *editedAgain );
    }

    bool CatalogDocument::createVariant( int32 elementIndex )
    {
        if ( canCreateVariant( elementIndex ) == false )
        {
            _error = "only a row of a catalog listed in the inheritance rules can have a variant";
            return false;
        }
        const CatalogXMLElement& row    = _parsed.getElement( elementIndex );
        const string&            key    = *_inheritance.findKeyAttribute( row._name );
        const string&            id     = row._listAttribute[row.findAttribute( key ).value()]._value; // 변형을 만들 수 있는 행은 열쇠 속성이 있다(canCreateVariant)
        const Group*             pGroup = CatalogDocumentInternal::findGroup( _listGroup, row._name );
        if ( pGroup == nullptr )
        {
            _error = "only a table row can have a variant";
            return false;
        }
        StringBuilder<constant::buffer::kMax256> variantBase; // 파일에 저장되는 id 의 바탕이라 자르지 않는다
        variantBase.appendFormat( "%#_variant", id );
        const vector<CatalogXMLNewAttribute> listAttribute{
            CatalogXMLNewAttribute{ key, CatalogDocumentInternal::makeUniqueValue( *this, *pGroup, key, variantBase.view() ) },
            CatalogXMLNewAttribute{ AssetXMLFormat::kBaseAttribute, id }
        };
        return addChild( _parsed.getRootIndex(), row._name, listAttribute );
    }

    void CatalogDocument::replaceText( string_view text )
    {
        if ( string_view( _text ) == text )
            return;
        (void)_state.getEditRecorder().edit( "Edit Text", [this, text]
        {
            _text = string( text );
            rebuildFromText();
            return true;
        } );
    }

    bool CatalogDocument::commitChildEdit( string_view text )
    {
        const bool bHadError = _inheritance.getError().empty() == false;
        return _state.getEditRecorder().edit( "Edit Child", [this, text, bHadError]
        {
            const string before = _text; // 펼치지 못하는 글이면 돌린다 — 끄는 구간을 쥔 동안 맨 위 단계를 되돌려 거절할 수 없다
            if ( applyParsedText( text ) == false )
                return false;
            if ( bHadError || _inheritance.getError().empty() )
                return true;
            const string reason = _inheritance.getError();
            _text               = before;
            rebuildFromText();
            _error = reason;
            return false;
        } );
    }

    bool CatalogDocument::validateChildRow( int32 rowIndex )
    {
        if ( canCreateVariant( rowIndex ) )
            return true;
        _error = "only a row of a catalog listed in the inheritance rules has child fields";
        return false;
    }

    bool CatalogDocument::setChildCell( int32 rowIndex, const CatalogChildPath& path, string_view column, string_view value )
    {
        using Internal = CatalogDocumentInternal;
        if ( validateChildRow( rowIndex ) == false || path.empty() )
            return false;
        const CatalogXMLElement& row         = _parsed.getElement( rowIndex );
        const XMLNode            parentEntry = _inheritance.findParentEntry( row );
        CatalogChildDraft        draft{ _text, rowIndex, *this };
        const CatalogChildStep&  leaf    = path.back();
        const optional<int32>    written = draft.find( path );

        if ( _inheritance.findChildSchema( row, path ) == nullptr )
        {
            // 규칙에 없는 칸은 그 이름 전체가 한 값이다 — 부모와 같아지면 전체를 지운다.
            if ( written.has_value() == false )
            {
                _error = "override the inherited elements before editing them";
                return false;
            }
            if ( draft.setAttribute( *written, column, value ) == false )
                return false;
            const CatalogChildPath ownerPath  = Internal::makeOwnerPath( path );
            const int32            ownerIndex = draft.find( ownerPath ).value(); // 적은 원소의 담는 원소다
            if ( Internal::isGroupSameAsParent( draft, ownerIndex, parentEntry.isValid() ? CatalogInheritanceView::findByPath( parentEntry, ownerPath ) : XMLNode{}, leaf._name ) )
            {
                if ( draft.removeGroup( ownerIndex, leaf._name ) == false || Internal::pruneEmpty( draft, parentEntry, ownerPath ) == false )
                    return false;
            }
            return commitChildEdit( draft.getText() );
        }

        const XMLNode parentNode = parentEntry.isValid() ? CatalogInheritanceView::findByPath( parentEntry, path ) : XMLNode{};
        const bool    bKey       = leaf._keyAttribute.empty() == false && column == string_view( leaf._keyAttribute );
        if ( bKey && parentNode.isValid() )
        {
            _error = "the key of an inherited element cannot be changed";
            return false;
        }
        const optional<uint32> opIndex   = written.has_value() ? draft.get( *written ).findAttribute( DataInheritance::kOpAttribute ) : nullopt;
        const bool             bReplaced = opIndex.has_value() && draft.get( *written )._listAttribute[*opIndex]._value == DataInheritance::kOpReplace;
        const string           columnName{ column };
        const utf8*            pInherited = parentNode.isValid() && bReplaced == false && bKey == false ? parentNode.findAttribute( columnName.c_str() ) : nullptr;
        if ( pInherited != nullptr && value == string_view( pInherited ) )
        {
            if ( written.has_value() == false || draft.get( *written ).findAttribute( column ).has_value() == false )
                return true;
            if ( draft.removeAttribute( *written, column ) == false || Internal::pruneEmpty( draft, parentEntry, path ) == false )
                return false;
            return commitChildEdit( draft.getText() );
        }
        const optional<int32> target = draft.ensure( path );
        if ( target.has_value() == false || draft.setAttribute( *target, column, value ) == false )
            return false;
        return commitChildEdit( draft.getText() );
    }

    bool CatalogDocument::unsetChildCell( int32 rowIndex, const CatalogChildPath& path, string_view column )
    {
        if ( validateChildRow( rowIndex ) == false || path.empty() )
            return false;
        CatalogChildDraft     draft{ _text, rowIndex, *this };
        const optional<int32> written = draft.find( path );
        if ( written.has_value() == false || draft.get( *written ).findAttribute( column ).has_value() == false )
        {
            _error = "the element has no such attribute";
            return false;
        }
        if ( draft.removeAttribute( *written, column ) == false || CatalogDocumentInternal::pruneEmpty( draft, _inheritance.findParentEntry( _parsed.getElement( rowIndex ) ), path ) == false )
            return false;
        return commitChildEdit( draft.getText() );
    }

    bool CatalogDocument::addChildNode( int32 rowIndex, const CatalogChildPath& ownerPath, string_view name, string_view keyAttribute )
    {
        if ( validateChildRow( rowIndex ) == false )
            return false;
        const CatalogXMLElement& row = _parsed.getElement( rowIndex );
        CatalogChildDraft        draft{ _text, rowIndex, *this };
        const string             nameText{ name };
        if ( keyAttribute.empty() == false )
        {
            const string          keyName{ keyAttribute };
            const XMLNode         flatOwner  = CatalogInheritanceView::findByPath( _inheritance.findFlatEntry( row ), ownerPath );
            const string          key        = EditorNaming::makeUnique( "new", "_", [&]( string_view candidate )
            {
                for ( const XMLNode child : flatOwner.children( nameText.c_str() ) )
                {
                    if ( child.getAttributeText( keyName.c_str() ) == candidate )
                        return true;
                }
                return false;
            } );
            const optional<int32> ownerIndex = draft.ensure( ownerPath );
            if ( ownerIndex.has_value() == false || draft.appendChild( *ownerIndex, name, {
                                                                                              CatalogXMLNewAttribute{ keyName, key }
            } ) == false )
                return false;
            return commitChildEdit( draft.getText() );
        }

        // 규칙에 없는 칸: 적으면 그 이름 전체가 바뀌므로 물려받은 원소를 먼저 옮기고 더한다.
        const XMLNode         parentEntry  = _inheritance.findParentEntry( row );
        const XMLNode         parentOwner  = parentEntry.isValid() ? CatalogInheritanceView::findByPath( parentEntry, ownerPath ) : XMLNode{};
        const optional<int32> ensuredOwner = draft.ensure( ownerPath );
        if ( ensuredOwner.has_value() == false )
            return false;
        const int32                    ownerIndex = *ensuredOwner;
        vector<CatalogXMLNewAttribute> listAttribute;
        bool                           bWrote   = false;
        bool                           bCleared = false;
        for ( const int32 childIndex : draft.get( ownerIndex )._listChild )
        {
            const CatalogXMLElement& child = draft.get( childIndex );
            if ( child._name != nameText )
                continue;
            if ( child.findAttribute( DataInheritance::kOpAttribute ).has_value() )
            {
                bCleared = true;
                continue;
            }
            bWrote = true;
            listAttribute.clear();
            for ( const CatalogXMLElement::Attribute& attribute : child._listAttribute )
            {
                listAttribute.push_back( CatalogXMLNewAttribute{ attribute._name, attribute._value } );
            }
        }
        if ( bCleared && draft.removeGroup( ownerIndex, name ) == false )
            return false;
        const bool bUnchanged = bWrote == false && bCleared == false;
        if ( bUnchanged && parentOwner.isValid() )
        {
            for ( const XMLNode child : parentOwner.children( nameText.c_str() ) )
            {
                if ( draft.copyNode( ownerIndex, child ) == false )
                    return false;
                listAttribute.clear();
                for ( XMLNode::Attribute attribute = child.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                {
                    listAttribute.push_back( CatalogXMLNewAttribute{ string( attribute.getName() ), string( attribute.getValue() ) } );
                }
            }
        }
        if ( draft.appendChild( ownerIndex, name, listAttribute ) == false )
            return false;
        return commitChildEdit( draft.getText() );
    }

    bool CatalogDocument::removeChildNode( int32 rowIndex, const CatalogChildPath& path )
    {
        using Internal = CatalogDocumentInternal;
        if ( validateChildRow( rowIndex ) == false || path.empty() )
            return false;
        const CatalogXMLElement& row         = _parsed.getElement( rowIndex );
        const XMLNode            parentEntry = _inheritance.findParentEntry( row );
        CatalogChildDraft        draft{ _text, rowIndex, *this };
        const CatalogChildPath   ownerPath = Internal::makeOwnerPath( path );
        const optional<int32>    written   = draft.find( path );

        if ( _inheritance.findChildSchema( row, path ) == nullptr )
        {
            if ( written.has_value() == false )
            {
                _error = "override the inherited elements before removing one";
                return false;
            }
            if ( draft.removeElement( *written ) == false )
                return false;
            // 마지막 원소를 지우면 다시 물려받게 된다 - 지운 뜻대로 비운다.
            const int32   ownerIndex     = draft.find( ownerPath ).value(); // 지운 원소를 담던 원소다
            const XMLNode parentOwner    = parentEntry.isValid() ? CatalogInheritanceView::findByPath( parentEntry, ownerPath ) : XMLNode{};
            const bool    bAnyLeft       = ContainerUtil::containsIf( draft.get( ownerIndex )._listChild, [&]( int32 childIndex )
            { return draft.get( childIndex )._name == path.back()._name; } );
            const bool    bParentHasType = bAnyLeft == false && parentOwner.isValid() && parentOwner.findChild( path.back()._name.c_str() ).isValid();
            if ( bParentHasType &&
                 draft.appendChild( ownerIndex, path.back()._name, {
                                                                       CatalogXMLNewAttribute{ DataInheritance::kOpAttribute, DataCatalogInheritance::kOpClear }
            } ) == false )
                return false;
            return commitChildEdit( draft.getText() );
        }

        const bool bInherited = parentEntry.isValid() && CatalogInheritanceView::findByPath( parentEntry, path ).isValid();
        if ( written.has_value() && draft.removeElement( *written ) == false )
            return false;
        if ( bInherited )
        {
            const optional<int32> target = draft.ensure( path );
            if ( target.has_value() == false || draft.setAttribute( *target, DataInheritance::kOpAttribute, DataInheritance::kOpRemove ) == false )
                return false;
        }
        else if ( Internal::pruneEmpty( draft, parentEntry, ownerPath ) == false )
        {
            return false;
        }
        return commitChildEdit( draft.getText() );
    }

    bool CatalogDocument::restoreChildNode( int32 rowIndex, const CatalogChildPath& path )
    {
        if ( validateChildRow( rowIndex ) == false || path.empty() )
            return false;
        CatalogChildDraft     draft{ _text, rowIndex, *this };
        const optional<int32> written = draft.find( path );
        if ( written.has_value() == false || draft.removeElement( *written ) == false )
            return false;
        if ( CatalogDocumentInternal::pruneEmpty( draft, _inheritance.findParentEntry( _parsed.getElement( rowIndex ) ), CatalogDocumentInternal::makeOwnerPath( path ) ) == false )
            return false;
        return commitChildEdit( draft.getText() );
    }

    bool CatalogDocument::moveChildNode( int32 rowIndex, const CatalogChildPath& path, StepDirection direction )
    {
        const bool bKeyedPath = path.empty() == false && path.back()._keyAttribute.empty() == false;
        if ( validateChildRow( rowIndex ) == false || bKeyedPath == false )
            return false;
        const bool              bEarlier  = direction == StepDirection::Previous;
        const CatalogChildStep& leaf      = path.back();
        const XMLNode           flatOwner = CatalogInheritanceView::findByPath( _inheritance.findFlatEntry( _parsed.getElement( rowIndex ) ), CatalogDocumentInternal::makeOwnerPath( path ) );
        vector<string>          listKey;
        for ( const XMLNode child : flatOwner.children( leaf._name.c_str() ) )
        {
            listKey.push_back( string( child.getAttributeText( leaf._keyAttribute.c_str() ) ) );
        }
        size_t position = 0;
        while ( position < listKey.size() && listKey[position] != leaf._key )
        {
            ++position;
        }
        if ( position >= listKey.size() )
        {
            _error = "the element to move is not in the merged list";
            return false;
        }
        const bool bAtFirst = bEarlier && position == 0;
        const bool bAtLast  = bEarlier == false && position + 1 == listKey.size();
        if ( bAtFirst || bAtLast )
            return true;

        CatalogChildDraft draft{ _text, rowIndex, *this };
        // 아래 `find( path ).value()` 는 방금 만든(있는) 원소를 고칠 때마다 다시 짚는다.
        const optional<int32> ensured         = draft.ensure( path );
        const bool            bAnchorsRemoved = ensured.has_value() && draft.removeAttribute( *ensured, DataInheritance::kBeforeAttribute ) && draft.removeAttribute( draft.find( path ).value(), DataInheritance::kAfterAttribute );
        if ( bAnchorsRemoved == false )
            return false;
        // 위에서 아래로 차례로 얹으므로 맨 뒤로 옮겨 적어야 기준 열쇠가 그때 이미 있다(이 항목이 더한 원소여도).
        if ( draft.moveToEnd( draft.find( path ).value() ) == false )
            return false;
        const int32 target = draft.find( path ).value();
        const bool  bSet   = bEarlier ? draft.setAttribute( target, DataInheritance::kBeforeAttribute, listKey[position - 1] ) : draft.setAttribute( target, DataInheritance::kAfterAttribute, listKey[position + 1] );
        return bSet && commitChildEdit( draft.getText() );
    }

    bool CatalogDocument::resetChildOrder( int32 rowIndex, const CatalogChildPath& path )
    {
        if ( validateChildRow( rowIndex ) == false || path.empty() )
            return false;
        CatalogChildDraft     draft{ _text, rowIndex, *this };
        const optional<int32> written = draft.find( path );
        if ( written.has_value() == false )
            return true;
        if ( draft.removeAttribute( *written, DataInheritance::kBeforeAttribute ) == false || draft.removeAttribute( draft.find( path ).value(), DataInheritance::kAfterAttribute ) == false )
            return false;
        if ( CatalogDocumentInternal::pruneEmpty( draft, _inheritance.findParentEntry( _parsed.getElement( rowIndex ) ), path ) == false )
            return false;
        return commitChildEdit( draft.getText() );
    }

    bool CatalogDocument::clearChildGroup( int32 rowIndex, const CatalogChildPath& ownerPath, string_view name )
    {
        if ( validateChildRow( rowIndex ) == false )
            return false;
        CatalogChildDraft     draft{ _text, rowIndex, *this };
        const optional<int32> ownerIndex = draft.ensure( ownerPath );
        if ( ownerIndex.has_value() == false || draft.removeGroup( *ownerIndex, name ) == false )
            return false;
        if ( draft.appendChild( *ownerIndex, name, {
                                                       CatalogXMLNewAttribute{ DataInheritance::kOpAttribute, DataCatalogInheritance::kOpClear }
        } ) == false )
            return false;
        return commitChildEdit( draft.getText() );
    }

    bool CatalogDocument::inheritChildGroup( int32 rowIndex, const CatalogChildPath& ownerPath, string_view name )
    {
        if ( validateChildRow( rowIndex ) == false )
            return false;
        CatalogChildDraft     draft{ _text, rowIndex, *this };
        const optional<int32> ownerIndex = draft.find( ownerPath );
        if ( ownerIndex.has_value() == false )
            return true;
        if ( draft.removeGroup( *ownerIndex, name ) == false || CatalogDocumentInternal::pruneEmpty( draft, _inheritance.findParentEntry( _parsed.getElement( rowIndex ) ), ownerPath ) == false )
            return false;
        return commitChildEdit( draft.getText() );
    }

    bool CatalogDocument::overrideChildGroup( int32 rowIndex, const CatalogChildPath& ownerPath, string_view name )
    {
        if ( validateChildRow( rowIndex ) == false )
            return false;
        const string  nameText{ name };
        const XMLNode parentEntry = _inheritance.findParentEntry( _parsed.getElement( rowIndex ) );
        const XMLNode parentOwner = parentEntry.isValid() ? CatalogInheritanceView::findByPath( parentEntry, ownerPath ) : XMLNode{};
        if ( parentOwner.isValid() == false || parentOwner.findChild( nameText.c_str() ).isValid() == false )
        {
            _error = "there is nothing to override";
            return false;
        }
        CatalogChildDraft     draft{ _text, rowIndex, *this };
        const optional<int32> ownerIndex = draft.ensure( ownerPath );
        if ( ownerIndex.has_value() == false || draft.removeGroup( *ownerIndex, name ) == false )
            return false;
        for ( const XMLNode child : parentOwner.children( nameText.c_str() ) )
        {
            if ( draft.copyNode( *ownerIndex, child ) == false )
                return false;
        }
        return commitChildEdit( draft.getText() );
    }
} // namespace sw::editor
