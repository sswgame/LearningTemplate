#include "pch.h"

#include "Editor/Common/Workspace/Asset/ReflectedItemListEditor.h"

#include "Editor/Common/Workspace/Asset/ReflectedXMLDocument.h"

namespace sw::editor
{
    ReflectedItemListEditor::ReflectedItemListEditor( string_view listName, string_view keyAttribute )
        : _pDocument{ make_unique<ReflectedXMLDocument>() }
        , _listName{ listName }
        , _keyAttribute{ keyAttribute }
    {
    }

    ReflectedItemListEditor::~ReflectedItemListEditor() = default;

    expected<void> ReflectedItemListEditor::openText( bool bTextRead, const TypeInfo& type, string_view text, string_view sourceID )
    {
        if ( bTextRead == false )
        {
            _pDocument->clear();
            return {};
        }
        expected<void> opened = _pDocument->load( type, text, sourceID );
        if ( opened.has_value() == false )
            _pDocument->clear();
        return opened;
    }

    void ReflectedItemListEditor::registerDocumentEditRecorder( const DocumentEditRecorder& recorder )
    {
        _pDocument->registerDocumentEditRecorder( recorder );
    }

    string ReflectedItemListEditor::captureText() const
    {
        return _pDocument->getText();
    }

    bool ReflectedItemListEditor::isEditable() const
    {
        return _pDocument->isEditable();
    }

    const string& ReflectedItemListEditor::getBaseID() const
    {
        return _pDocument->getBaseID();
    }

    vector<hashed_string> ReflectedItemListEditor::collectHiddenProperties( optional<uint32> selected ) const
    {
        vector<hashed_string> listHidden;
        if ( selected.has_value() && _pDocument->isInheritedItem( _listName, *selected ) )
            listHidden.push_back( hashed_string( _keyAttribute ) );
        return listHidden;
    }

    bool ReflectedItemListEditor::commitProperty( uint32 index, const void* pItem, const TypeInfo& itemType, const PropertyInfo& property )
    {
        return _pDocument->commitItemProperty( _listName, index, pItem, itemType, property );
    }

    bool ReflectedItemListEditor::duplicate( uint32 index )
    {
        return _pDocument->duplicateItem( _listName, index, _keyAttribute );
    }

    bool ReflectedItemListEditor::remove( uint32 index )
    {
        return _pDocument->removeItem( _listName, index );
    }
} // namespace sw::editor
