#include "pch.h"

#include "Programs/ReflectionParser/TypeMap/ContainerTypeMap.h"

#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"
#include "Programs/ReflectionParser/TypeMap/TypeSpelling.h"

namespace sw
{
    ContainerTypeMap::ContainerTypeMap()
        : _listRule{}
    {
    }

    void ContainerTypeMap::clear()
    {
        _listRule.clear();
    }

    void ContainerTypeMap::registerRule( const ContainerTypeRule& rule )
    {
        _listRule.push_back( rule );
    }

    const ContainerTypeRule* ContainerTypeMap::findByMatch( const string_view match ) const
    {
        for ( const ContainerTypeRule& rule : _listRule )
        {
            if ( string_view{ rule._match } == match )
                return &rule;
        }
        return nullptr;
    }

    const ContainerTypeRule* ContainerTypeMap::findByWrapperStem( const string_view wrapperStem ) const
    {
        for ( const ContainerTypeRule& rule : _listRule )
        {
            if ( string_view{ rule._type } == wrapperStem )
                return &rule;
        }
        return nullptr;
    }

    const ContainerTypeRule* ContainerTypeMap::match( const string_view clangTypeSpelling, const TypeNameMap& typeNameMap ) const
    {
        // 바깥 템플릿 이름이 규칙과 같아야 맞는다(`TypeSpelling::outerTemplateName` 설명 — 부분 문자열로 맞추면 `TextureAsset` 이
        // set 이 된다).
        const string_view templateName = TypeSpelling::outerTemplateName( typeNameMap.stripDecorations( clangTypeSpelling ) );
        return templateName.empty() ? nullptr : findByMatch( templateName );
    }
} // namespace sw
