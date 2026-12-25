#include "pch.h"

#include "Engine/Data/Content/GlobalAssetPath.h"

#include "Core/Log/Logger.h"

#include "Engine/Data/Content/AssetIndex.h"

namespace sw
{
    string GlobalAssetPath::getPath() const
    {
        string text = GlobalString::get();
        if ( AssetIndex::isReferenceText( text ) == false )
            return text;
        expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( text );
        if ( target.has_value() )
            return std::move( target->_path );
        SW_LOG_ERROR_ID( "GlobalAssetPath.Unresolved", "전역 변수의 에셋 참조 '%#' 를 풀지 못했다: %#", text, target.error() );
        return text;
    }
} // namespace sw
