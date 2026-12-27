#include "pch.h"

#include "Engine/Text/FontCatalogDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void FontCatalogDef::validate( ValidationContext& context ) const
    {
        vector<string> names;
        for ( const FontFamilyDef& family : _families )
        {
            names.push_back( family._name );
        }
        for ( const SystemFontFamilyDef& family : _systemFamilies )
        {
            names.push_back( family._name );
        }
        for ( size_t index = 0; index < names.size(); ++index )
        {
            if ( names[index].empty() )
            {
                context.addError( "FontCatalog.FontCatalogFamilyWithout", "[Text] Font catalog has a family without a name" );
                continue;
            }
            for ( size_t other = index + 1; other < names.size(); ++other )
            {
                if ( StringUtil::equals( names[index], names[other], TextCase::IgnoreCase ) )
                    context.addError( "FontCatalog.FontCatalogNamesFamily", "[Text] Font catalog names family '%#' twice", names[index].c_str() );
            }
        }
        for ( const FontFamilyDef& family : _families )
        {
            if ( family._faceList.empty() )
                context.addError( "FontCatalog.FontFamilyNoFaces", "[Text] Font family '%#' has no faces", family._name.c_str() );
            for ( const FontFaceDef& face : family._faceList )
            {
                if ( face._path.empty() )
                    context.addError( "FontCatalog.FontFamilyFaceWithout", "[Text] Font family '%#' has a face without a path", family._name.c_str() );
            }
        }
        if ( findFamily( _defaultFamily ) == nullptr )
            context.addError( "FontCatalog.FontCatalogDefaultFamily", "[Text] Font catalog default family '%#' is not a shipped family", _defaultFamily.c_str() );
        // 폴백 없음 — 빠진 값은 0 이라 여기서 걸린다(1024² × 8 상수였던 자리, 감사 RN-14).
        if ( GlyphAtlasLayout{ _glyphAtlasPageSize, _glyphAtlasMaxPageCount, _glyphRetainFrameCount }.isValid() == false )
            context.addError( "FontCatalog.GlyphAtlasLayoutOutOfRange", "[Text] Font catalog glyph atlas page size %# (%#..%#), max page count %# (1..%#) or retain frame count %# (1..%#) is missing or out of range", _glyphAtlasPageSize, GlyphAtlasLayout::kMinPageSize, GlyphAtlasLayout::kMaxPageSize, _glyphAtlasMaxPageCount, GlyphAtlasLayout::kMaxPageCount, _glyphRetainFrameCount, GlyphAtlasLayout::kMaxRetainFrameCount );
    }

    const FontFamilyDef* FontCatalogDef::findFamily( string_view name ) const
    {
        return VectorUtil::findIf( _families, [&]( const FontFamilyDef& family )
        { return StringUtil::equals( family._name, name, TextCase::IgnoreCase ); } );
    }

    const SystemFontFaceDef* SystemFontFamilyDef::findPlatformFace( string_view platformName ) const
    {
        return VectorUtil::findBy<&SystemFontFaceDef::_platform>( _platformFaces, platformName );
    }

    const SystemFontFamilyDef* FontCatalogDef::findSystemFamily( string_view name ) const
    {
        return VectorUtil::findIf( _systemFamilies, [&]( const SystemFontFamilyDef& family )
        { return StringUtil::equals( family._name, name, TextCase::IgnoreCase ); } );
    }

    /** @brief 글꼴 카탈로그 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( FontCatalog, AssetTypeDesc::makeDataFile( "fontcatalog", AssetPathRule{ {}, {}, "font_catalog.xml" }, AssetTypeLoader::of<FontCatalogDef>() ) );
} // namespace sw
