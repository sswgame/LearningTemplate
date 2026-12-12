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

            /** @brief `texture_` 뒤 꼬리 하나의 차원 · 다중 표본입니다. */
            struct TextureShapeRow
            {
                string_view                    _suffix;
                WebGPUShaderBinding::Dimension _dimension;
                uint8                          _bMultisample;
            };
            // https://www.w3.org/TR/WGSL/#sampled-texture-type · #multisampled-texture-type · #texture-depth · #texture-storage
            static constexpr TextureShapeRow kArrTextureShape[] = {
                {             "1d",        WebGPUShaderBinding::Dimension::D1, SW_FALSE},
                {             "2d",        WebGPUShaderBinding::Dimension::D2, SW_FALSE},
                {       "2d_array",   WebGPUShaderBinding::Dimension::D2Array, SW_FALSE},
                {             "3d",        WebGPUShaderBinding::Dimension::D3, SW_FALSE},
                {           "cube",      WebGPUShaderBinding::Dimension::Cube, SW_FALSE},
                {     "cube_array", WebGPUShaderBinding::Dimension::CubeArray, SW_FALSE},
                {"multisampled_2d",        WebGPUShaderBinding::Dimension::D2,  SW_TRUE},
            };

            /** @brief `texture_` 뒤 꼬리 @p suffix 의 차원을 채웁니다. 모르는 꼬리면 false 입니다. */
            [[nodiscard]] static bool readTextureShape( string_view suffix, WebGPUShaderBinding& ioBinding )
            {
                for ( const TextureShapeRow& row : kArrTextureShape )
                {
                    if ( row._suffix != suffix )
                        continue;
                    ioBinding._dimension    = row._dimension;
                    ioBinding._bMultisample = row._bMultisample;
                    return true;
                }
                return false;
            }

            /** @brief `<a>` · `<a, b>` 꼴의 형식 인자를 읽습니다(둘째는 없어도 된다). 꺾쇠로 열고 닫지 않으면 false 입니다. */
            [[nodiscard]] static bool readTemplateArguments( TextCursor& ioCursor, string_view& outFirst, string_view& outSecond )
            {
                ioCursor.skipSpace();
                if ( ioCursor.consume( '<' ) == false )
                    return false;
                ioCursor.skipSpace();
                outFirst = ioCursor.readIdentifier();
                ioCursor.skipSpace();
                if ( ioCursor.consume( ',' ) )
                {
                    ioCursor.skipSpace();
                    outSecond = ioCursor.readIdentifier();
                    ioCursor.skipSpace();
                }
                return outFirst.empty() == false && ioCursor.consume( '>' );
            }

            /** @brief 표본 형식 이름(f32 · i32 · u32)을 읽습니다. 모르는 이름이면 false 입니다. */
            [[nodiscard]] static bool readSampleKind( string_view name, WebGPUShaderBinding::SampleKind& outKind )
            {
                if ( name == "f32" )
                    outKind = WebGPUShaderBinding::SampleKind::Float;
                else if ( name == "i32" )
                    outKind = WebGPUShaderBinding::SampleKind::SignedInt;
                else if ( name == "u32" )
                    outKind = WebGPUShaderBinding::SampleKind::UnsignedInt;
                else
                    return false;
                return true;
            }

            /** @brief 저장 텍스처 접근 이름(read · write · read_write)을 읽습니다. 모르는 이름이면 false 입니다. */
            [[nodiscard]] static bool readAccess( string_view name, WebGPUShaderBinding::Access& outAccess )
            {
                if ( name == "read" )
                    outAccess = WebGPUShaderBinding::Access::Read;
                else if ( name == "write" )
                    outAccess = WebGPUShaderBinding::Access::Write;
                else if ( name == "read_write" )
                    outAccess = WebGPUShaderBinding::Access::ReadWrite;
                else
                    return false;
                return true;
            }

            /** @brief 자원 형식(주소 공간 없는 `var`) 하나를 읽습니다. 샘플러 · 텍스처 · 깊이 텍스처 · 저장 텍스처가 아니면 false 입니다. */
            [[nodiscard]] static bool readHandleType( TextCursor& ioCursor, WebGPUShaderBinding& ioBinding )
            {
                using Kind                 = WebGPUShaderBinding::Kind;
                const string_view typeName = ioCursor.readIdentifier();
                if ( typeName == "sampler" || typeName == "sampler_comparison" )
                {
                    ioBinding._kind = typeName == "sampler" ? Kind::Sampler : Kind::ComparisonSampler;
                    return true;
                }
                constexpr string_view kDepthPrefix   = "texture_depth_";
                constexpr string_view kStoragePrefix = "texture_storage_";
                constexpr string_view kTexturePrefix = "texture_";
                string_view           first;
                string_view           second;
                if ( StringUtil::startsWith( typeName, kDepthPrefix ) )
                {
                    ioBinding._kind = Kind::DepthTexture;
                    return readTextureShape( typeName.substr( kDepthPrefix.size() ), ioBinding );
                }
                if ( StringUtil::startsWith( typeName, kStoragePrefix ) )
                {
                    ioBinding._kind  = Kind::StorageTexture;
                    const bool bRead = readTextureShape( typeName.substr( kStoragePrefix.size() ), ioBinding ) && readTemplateArguments( ioCursor, first, second ) &&
                                       readAccess( second, ioBinding._access );
                    ioBinding._texelFormat = first;
                    return bRead;
                }
                if ( StringUtil::startsWith( typeName, kTexturePrefix ) == false )
                    return false;
                ioBinding._kind = Kind::Texture;
                return readTextureShape( typeName.substr( kTexturePrefix.size() ), ioBinding ) && readTemplateArguments( ioCursor, first, second ) &&
                       readSampleKind( first, ioBinding._sampleKind );
            }

            /**
             * @brief `@binding(N)` 뒤의 선언 `var<공간, 접근> 이름 : 형식` 을 읽어 @p ioBinding 의 종류를 채웁니다. 읽지 못하면 false 입니다.
             * @details https://www.w3.org/TR/WGSL/#var-decls — 주소 공간이 없으면 자원(handle)이다. storage 의 접근을 적지 않으면 read 다.
             */
            [[nodiscard]] static bool readDeclaration( TextCursor& ioCursor, WebGPUShaderBinding& ioBinding )
            {
                ioCursor.skipSpace();
                if ( ioCursor.consumeWord( "var" ) == false )
                    return false;
                ioCursor.skipSpace();
                string_view addressSpace;
                string_view access;
                const bool  bHasAddressSpace = ioCursor.peek() == '<';
                if ( bHasAddressSpace && readTemplateArguments( ioCursor, addressSpace, access ) == false )
                    return false;
                ioCursor.skipSpace();
                if ( ioCursor.readIdentifier().empty() )
                    return false;
                ioCursor.skipSpace();
                if ( ioCursor.consume( ':' ) == false )
                    return false;
                ioCursor.skipSpace();
                if ( bHasAddressSpace == false )
                    return readHandleType( ioCursor, ioBinding );
                if ( addressSpace == "uniform" )
                {
                    ioBinding._kind = WebGPUShaderBinding::Kind::UniformBuffer;
                    return true;
                }
                if ( addressSpace != "storage" )
                    return false;
                if ( access.empty() || access == "read" )
                    ioBinding._kind = WebGPUShaderBinding::Kind::ReadOnlyStorageBuffer;
                else if ( access == "read_write" )
                    ioBinding._kind = WebGPUShaderBinding::Kind::StorageBuffer;
                else
                    return false;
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

    expected<void> WebGPUShaderContainer::collectBindings( string_view wgsl, vector<WebGPUShaderBinding>& outListBinding )
    {
        using Internal = WebGPUShaderContainerInternal;
        outListBinding.clear();
        constexpr string_view kGroup   = "@group";
        size_t                position = wgsl.find( kGroup );
        while ( position != string_view::npos )
        {
            TextCursor          cursor{ wgsl, position };
            uint32              group = 0;
            WebGPUShaderBinding binding{};
            // Tint 는 `@group(0) @binding(N)` 순서로 쓴다(기억) — 다른 순서는 바인딩으로 보지 않는다.
            const bool bGroupZero = Internal::readAttribute( cursor, kGroup, group ) && group == 0;
            if ( bGroupZero && Internal::readAttribute( cursor, "@binding", binding._binding ) )
            {
                if ( Internal::readDeclaration( cursor, binding ) == false )
                    return unexpected( cursor.makeError( "the WGSL group 0 binding is not a known buffer, sampler or texture declaration" ) );
                outListBinding.push_back( binding );
            }
            position = wgsl.find( kGroup, position + kGroup.size() );
        }
        VectorUtil::sortUnique( outListBinding, []( const WebGPUShaderBinding& lhs, const WebGPUShaderBinding& rhs )
        { return lhs._binding < rhs._binding; } );
        return {};
    }
} // namespace sw
