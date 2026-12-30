#include "pch.h"

#include "Engine/Data/Content/AssetCookPath.h"

#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"

namespace sw
{
    string AssetCookPath::toCookedPath( string_view path )
    {
        const AssetTypeRegistry::SuffixMatch match     = AssetTypeRegistry::findSuffix( path );
        const bool                           bCookName = match.isMatched() && match._pSuffix->_role != AssetSuffixRole::Plain && match._pType->_cookedSuffix.empty() == false;
        if ( bCookName == false )
            return {};
        string cooked( path.substr( 0, path.size() - match._pSuffix->_text.size() ) );
        cooked += match._pType->_cookedSuffix;
        return cooked;
    }

    bool AssetCookPath::isCookableSource( string_view path, const AssetTypeDesc& type )
    {
        const AssetTypeRegistry::SuffixMatch match = AssetTypeRegistry::findSuffix( path );
        return match.hasRole( AssetSuffixRole::CookSource ) && match._pType->_name == type._name;
    }

    string AssetCookPath::toSourcePath( string_view path, const AssetTypeDesc& type )
    {
        if ( path.empty() || isCookableSource( path, type ) )
            return string( path );

        const string_view canonical = type.findCanonicalSourceSuffix();
        if ( canonical.empty() )
            return string( path );

        // 같은 종류의 쿠킹하지 않는 이름(쿠킹본 · 확장자 없는 이름)은 그 접미사를 원본으로 바꾼다.
        const AssetTypeRegistry::SuffixMatch match       = AssetTypeRegistry::findSuffix( path );
        const bool                           bSameType   = match.isMatched() && match._pType->_name == type._name;
        const bool                           bCookedName = bSameType && ( match._pSuffix->_role == AssetSuffixRole::Cooked || match._pSuffix->_role == AssetSuffixRole::CookedAlias );
        // 등록이 점 없는 접미사를 받지 않는다(`AssetTypeAutoRegister::subscribeType`). 끝의 확장자가 원본의 마지막 확장자(`.xml`)와 같으면 그 자리에 넣는다(`level.xml` → `level.scene.xml`).
        const size_t lastDot = canonical.rfind( '.' );
        SW_ASSERT( lastDot != string_view::npos );
        const string_view lastExtension = canonical.substr( lastDot );
        size_t            stemLength    = path.size();
        if ( bCookedName )
            stemLength -= match._pSuffix->_text.size();
        else if ( StringUtil::endsWith( path, lastExtension, TextCase::IgnoreCase ) )
            stemLength -= lastExtension.size();
        string sourcePath( path.substr( 0, stemLength ) );
        sourcePath += canonical;
        return sourcePath;
    }
} // namespace sw
