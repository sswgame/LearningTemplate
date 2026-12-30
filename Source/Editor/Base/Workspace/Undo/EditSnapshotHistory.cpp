#include "pch.h"

#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"

namespace sw::editor
{
    uint64 EditSnapshotBytes::measureReflected( const TypeInfo& type, const void* pInstance )
    {
        // 바이너리 직렬화 크기는 글 · 원소 · 중첩 값의 양을 따라간다. 단계마다 한 번(끄는 구간이면 놓을 때 한 번)이라 찍기(사본)와 같은 차수다.
        vector<uint8> buffer;
        if ( BinarySerializer::serialize( pInstance, type, buffer ) == false )
            return 0; // 직렬화가 까닭을 오류로 남겼다
        return static_cast<uint64>( buffer.size() );
    }

    EditTextChange EditTextChange::make( string_view before, string_view after )
    {
        const size_t beforeSize = before.size();
        const size_t afterSize  = after.size();
        const size_t minSize    = MathUtil::min( beforeSize, afterSize );
        size_t       prefix     = 0;
        while ( prefix < minSize && before[prefix] == after[prefix] )
        {
            ++prefix;
        }
        size_t suffix = 0;
        while ( suffix < minSize - prefix && before[beforeSize - 1 - suffix] == after[afterSize - 1 - suffix] )
        {
            ++suffix;
        }
        return EditTextChange{ string{ before.substr( prefix, beforeSize - prefix - suffix ) }, string{ after.substr( prefix, afterSize - prefix - suffix ) }, static_cast<uint32>( prefix ),
                               static_cast<uint32>( suffix ) };
    }

    string EditTextChange::rebuild( string_view currentText, string_view middle ) const
    {
        const size_t prefixLength = static_cast<size_t>( _prefixLength );
        const size_t suffixLength = static_cast<size_t>( _suffixLength );
        if ( currentText.size() < prefixLength + suffixLength )
            return string{ currentText };
        string result;
        result.reserve( prefixLength + middle.size() + suffixLength );
        result.append( currentText.substr( 0, prefixLength ) );
        result.append( middle );
        result.append( currentText.substr( currentText.size() - suffixLength ) );
        return result;
    }
} // namespace sw::editor
