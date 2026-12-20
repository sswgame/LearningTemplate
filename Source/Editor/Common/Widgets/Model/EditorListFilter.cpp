#include "pch.h"

#include "Editor/Common/Widgets/Model/EditorListFilter.h"

#include "Core/String/StringUtil.h"

namespace sw::editor
{
    EditorListFilter::EditorListFilter( const utf8* pFilter )
        : EditorListFilter{ pFilter == nullptr ? string_view{} : string_view{ pFilter } }
    {
    }

    EditorListFilter::EditorListFilter( string_view filter )
        : _filter{ StringUtil::trim( filter ) }
    {
    }

    bool EditorListFilter::matches( string_view field ) const
    {
        return StringUtil::contains( field, _filter, TextCase::IgnoreCase );
    }

    bool EditorListFilter::matchesAny( std::initializer_list<string_view> listField ) const
    {
        if ( _filter.empty() )
            return true;

        for ( const string_view field : listField )
        {
            if ( matches( field ) )
                return true;
        }
        return false;
    }
} // namespace sw::editor
