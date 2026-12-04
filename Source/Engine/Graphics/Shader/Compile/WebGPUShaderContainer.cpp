#include "pch.h"

#include "Engine/Graphics/Shader/Compile/WebGPUShaderContainer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"
#include "Core/String/TextCursor.h"

namespace sw
{
    namespace
    {
        struct WebGPUShaderContainerInternal
        {
            static void appendWord( vector<uint8>& ioBytes, uint32 value )
            {
                const size_t offset = ioBytes.size();
                ioBytes.resize( offset + sizeof( value ) );
                Memory::copy( ioBytes.data() + offset, &value, sizeof( value ) );
            }

            [[nodiscard]] static bool readWord( vector_reference<const uint8> bytes, size_t& ioOffset, uint32& outValue )
            {
                if ( sizeof( outValue ) > bytes.size() - ioOffset ) // 자리는 늘 안쪽이다 — 크기를 더하지 않고 뺀다(웹의 32 비트 size_t)
                    return false;
                Memory::copy( &outValue, bytes.data() + ioOffset, sizeof( outValue ) );
                ioOffset += sizeof( outValue );
                return true;
            }

            /** @brief 머리를 읽고 SPIR-V · WGSL 구간을 찾습니다. 크기가 꾸러미 밖이면 false 입니다. */
            [[nodiscard]] static bool locate( vector_reference<const uint8> bytes, vector_reference<const uint8>& outSpirv, vector_reference<const uint8>& outWgsl )
            {
                ByteReader reader{ bytes.data(), bytes.size() };
                if ( WebGPUShaderContainer::kFormat.check( reader ).has_value() == false )
                    return false;
                size_t offset = FormatDesc::kHeadBytes;
                uint32 size   = 0;
                if ( readWord( bytes, offset, size ) == false || size > bytes.size() - offset )
                    return false;
                outSpirv = bytes.subspan( offset, size );
                offset += size;
                if ( readWord( bytes, offset, size ) == false || size > bytes.size() - offset )
                    return false;
                outWgsl = bytes.subspan( offset, size );
                return true;
            }

            /** @brief `@<name>(N)` 의 N 을 읽습니다. 맞지 않으면 false 이고 @p ioCursor 는 그대로입니다. */
            [[nodiscard]] static bool readAttribute( TextCursor& ioCursor, string_view name, uint32& outValue )
            {
                TextCursor cursor = ioCursor;
                cursor.skipSpace();
                if ( cursor.consume( name ) == false )
                    return false;
                cursor.skipSpace();
                if ( cursor.consume( '(' ) == false )
                    return false;
                cursor.skipSpace();
                uint64      value{ 0 };
                string_view rest;
                if ( StringUtil::parseDecimalPrefix( cursor.getRest(), value, rest, std::numeric_limits<uint32>::max() ) == false )
                    return false;
                cursor.setPosition( cursor.getText().size() - rest.size() );
                cursor.skipSpace();
                if ( cursor.consume( ')' ) == false )
                    return false;
                outValue = static_cast<uint32>( value );
                ioCursor = cursor;
                return true;
            }
        };
    } // namespace

    void WebGPUShaderContainer::pack( vector_reference<const uint8> spirv, string_view wgsl, vector<uint8>& outBytes )
    {
        outBytes.clear();
        outBytes.reserve( sizeof( uint32 ) * 4 + spirv.size() + wgsl.size() );
        kFormat.write( outBytes );
        WebGPUShaderContainerInternal::appendWord( outBytes, static_cast<uint32>( spirv.size() ) );
        outBytes.insert( outBytes.end(), spirv.begin(), spirv.end() );
        WebGPUShaderContainerInternal::appendWord( outBytes, static_cast<uint32>( wgsl.size() ) );
        outBytes.insert( outBytes.end(), wgsl.begin(), wgsl.end() );
    }

    bool WebGPUShaderContainer::findSpirv( vector_reference<const uint8> bytes, vector_reference<const uint8>& outSpirv )
    {
        vector_reference<const uint8> wgsl;
        return WebGPUShaderContainerInternal::locate( bytes, outSpirv, wgsl );
    }

    bool WebGPUShaderContainer::findWgsl( vector_reference<const uint8> bytes, string_view& outWgsl )
    {
        vector_reference<const uint8> spirv;
        vector_reference<const uint8> wgsl;
        if ( WebGPUShaderContainerInternal::locate( bytes, spirv, wgsl ) == false )
            return false;
        outWgsl = string_view( reinterpret_cast<const utf8*>( wgsl.data() ), wgsl.size() );
        return true;
    }

    void WebGPUShaderContainer::collectBindings( string_view wgsl, vector<uint32>& outListBinding )
    {
        outListBinding.clear();
        constexpr string_view kGroup   = "@group";
        size_t                position = wgsl.find( kGroup );
        while ( position != string_view::npos )
        {
            TextCursor cursor{ wgsl, position };
            uint32     group   = 0;
            uint32     binding = 0;
            // Tint 는 `@group(0) @binding(N)` 순서로 쓴다(기억) — 다른 순서는 바인딩으로 보지 않는다.
            if ( WebGPUShaderContainerInternal::readAttribute( cursor, kGroup, group ) && group == 0 && WebGPUShaderContainerInternal::readAttribute( cursor, "@binding", binding ) )
                outListBinding.push_back( binding );
            position = wgsl.find( kGroup, position + kGroup.size() );
        }
        VectorUtil::sortUnique( outListBinding );
    }
} // namespace sw
