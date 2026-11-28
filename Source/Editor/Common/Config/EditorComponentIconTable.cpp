#include "pch.h"

#include "Editor/Common/Config/EditorComponentIconTable.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw::editor
{
    void EditorComponentIconTable::validate( ValidationContext& context ) const
    {
        for ( const EditorComponentCategoryIcon& row : _listCategory )
        {
            if ( findCategory( row._category ) != &row )
                context.addError( "EditorComponentIcon.DuplicateCategory", "Component icon table lists category '%#' twice", row._category.c_str() );
        }
    }

    const EditorComponentCategoryIcon* EditorComponentIconTable::findCategory( string_view category ) const
    {
        return VectorUtil::findBy<&EditorComponentCategoryIcon::_category>( _listCategory, category );
    }
} // namespace sw::editor
