#include "pch.h"

#include "Editor/Panels/Catalog/Model/CatalogTableEditModel.h"

#include "Core/String/StringBuilder.h"

#include "Editor/Panels/Catalog/Model/CatalogCurve.h"
#include "Editor/Panels/Catalog/Model/CatalogDocument.h"

namespace sw::editor
{
    namespace
    {
        struct CatalogTableEditModelInternal
        {
            static string describe( string_view verb, string_view groupName, string_view column )
            {
                StringBuilder<constant::buffer::kMax256> text;
                if ( column.empty() )
                    text.appendFormat( "%# %#", verb, groupName );
                else
                    text.appendFormat( "%# %#.%#", verb, groupName, column );
                return string( text.view() );
            }
        };
    } // namespace

    expected<string, string> CatalogTableEditModel::apply( CatalogDocument& inoutDocument ) const
    {
        using Internal = CatalogTableEditModelInternal;
        // 편집이 원소 인덱스를 바꾸므로 설명에 쓸 이름은 먼저 읽는다.
        string     groupName;
        const bool bElementInRange = _element.has_value() && *_element >= 0 && static_cast<size_t>( *_element ) < inoutDocument.getParsed().getElements().size();
        if ( bElementInRange )
            groupName = inoutDocument.getParsed().getElement( *_element )._name;
        const bool bNamesElement = _kind != Kind::None && _kind != Kind::AddRow;
        if ( bNamesElement && _element.has_value() == false )
            return unexpected<string>( "the edit names no element" );
        const int32 element = bNamesElement ? *_element : 0; // None · AddRow 는 원소를 읽지 않는다

        bool   bChanged = false;
        string description;
        switch ( _kind )
        {
            case Kind::None:
            {
                return unexpected<string>( string{} );
            }
            case Kind::SetCell:
            {
                bChanged    = inoutDocument.setCell( element, _column, _text );
                description = Internal::describe( "Edited", groupName, _column );
                break;
            }
            case Kind::UnsetCell:
            {
                bChanged    = inoutDocument.unsetCell( element, _column );
                description = Internal::describe( "Unset", groupName, _column );
                break;
            }
            case Kind::AddRow:
            {
                bChanged    = inoutDocument.addRow( _text );
                description = Internal::describe( "Added row to", _text, string_view() );
                break;
            }
            case Kind::RemoveRow:
            {
                bChanged    = inoutDocument.removeRow( element );
                description = Internal::describe( "Removed row from", groupName, string_view() );
                break;
            }
            case Kind::DuplicateRow:
            {
                bChanged    = inoutDocument.duplicateRow( element );
                description = Internal::describe( "Duplicated row in", groupName, string_view() );
                break;
            }
            case Kind::CreateVariant:
            {
                bChanged    = inoutDocument.createVariant( element );
                description = Internal::describe( "Created a variant in", groupName, string_view() );
                break;
            }
            case Kind::AddCurveKey:
            {
                bChanged    = CatalogCurve::addKey( inoutDocument, element );
                description = Internal::describe( "Added a key to", groupName, string_view() );
                break;
            }
            case Kind::SetCurveKeys:
            {
                bChanged    = CatalogCurve::applyEditedCurve( inoutDocument, element, _curve );
                description = Internal::describe( "Edited the keys of", groupName, string_view() );
                break;
            }
            case Kind::SetChildCell:
            {
                bChanged    = inoutDocument.setChildCell( element, _path, _column, _text );
                description = Internal::describe( "Edited child of", groupName, _column );
                break;
            }
            case Kind::UnsetChildCell:
            {
                bChanged    = inoutDocument.unsetChildCell( element, _path, _column );
                description = Internal::describe( "Unset child of", groupName, _column );
                break;
            }
            case Kind::AddChildNode:
            {
                bChanged    = inoutDocument.addChildNode( element, _path, _column, _text );
                description = Internal::describe( "Added child to", groupName, _column );
                break;
            }
            case Kind::RemoveChildNode:
            {
                bChanged    = inoutDocument.removeChildNode( element, _path );
                description = Internal::describe( "Removed child of", groupName, string_view() );
                break;
            }
            case Kind::RestoreChildNode:
            {
                bChanged    = inoutDocument.restoreChildNode( element, _path );
                description = Internal::describe( "Restored child of", groupName, string_view() );
                break;
            }
            case Kind::MoveChildEarlier:
            case Kind::MoveChildLater:
            {
                bChanged    = inoutDocument.moveChildNode( element, _path, _kind == Kind::MoveChildEarlier ? StepDirection::Previous : StepDirection::Next );
                description = Internal::describe( "Moved child of", groupName, string_view() );
                break;
            }
            case Kind::ResetChildOrder:
            {
                bChanged    = inoutDocument.resetChildOrder( element, _path );
                description = Internal::describe( "Reset the order of child of", groupName, string_view() );
                break;
            }
            case Kind::ClearChildGroup:
            {
                bChanged    = inoutDocument.clearChildGroup( element, _path, _column );
                description = Internal::describe( "Cleared children of", groupName, _column );
                break;
            }
            case Kind::InheritChildGroup:
            {
                bChanged    = inoutDocument.inheritChildGroup( element, _path, _column );
                description = Internal::describe( "Inherited children of", groupName, _column );
                break;
            }
            case Kind::OverrideChildGroup:
            {
                bChanged    = inoutDocument.overrideChildGroup( element, _path, _column );
                description = Internal::describe( "Overrode children of", groupName, _column );
                break;
            }
        }
        if ( bChanged == false )
            return unexpected<string>( inoutDocument.getError() );
        return description;
    }
} // namespace sw::editor
