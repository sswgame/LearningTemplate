#include "pch.h"

#include "Engine/Serialization/Reference/DataPath.h"

#include "Core/Log/Logger.h"

#include "Engine/Content/AssetIndex.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"

namespace sw
{
    void DataPath::registerSerializeHandler( SerializeContext& context )
    {
        // 쓰기는 색인의 정체성이다(에셋이 아닌 경로면 경로 글). 빈 글은 칸을 비운다 — 필수 칸이면 그 구조체의 읽기가 오류로 알린다.
        context.registerTextHandler(
            hashed_string( "DataPath" ), []( const void* pPointer )
        { return static_cast<const DataPath*>( pPointer )->makeReferenceText(); },
            []( void* pPointer, string_view stringView )
        { return static_cast<DataPath*>( pPointer )->assignReferenceText( stringView ); } );
    }

    string DataPath::makeReferenceText() const
    {
        return AssetIndex::makeIndexedReferenceText( _path );
    }

    bool DataPath::assignReferenceText( string_view text )
    {
        expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( text );
        if ( target.has_value() == false )
        {
            SW_LOG_ERROR_ID( "DataPath.ReferenceNotResolved", "'%#' is %# - the field keeps '%#'", target.error().detail(), target.error().message(), _path );
            return false;
        }
        _path = std::move( target->_path );
        return true;
    }
} // namespace sw
